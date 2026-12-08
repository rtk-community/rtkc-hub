# Analyse statique et dynamique du caster

Campagne de la PR 9 (28/11/2026), à la demande du propriétaire : d'autres outils que les
compilateurs, les sanitiseurs, valgrind et libFuzzer, sur tout le code (`src/`, `tests/`,
`fuzz/`, scripts shell par shellcheck, scripts Python par ruff). Ce fichier dit comment relancer les outils, comment lire leurs résultats, et
pourquoi chaque relevé restant est un faux positif, pour qu'une campagne suivante puisse
comparer.

## 1. Relancer

| Commande | Ce qu'elle fait | Durée (machine d'essai) |
|---|---|---|
| `make analyse` | gcc-14 `-fanalyzer`, scan-build-18, clang-tidy-18, cppcheck, fonctions non employées (nm, readelf), flawfinder, semgrep (règles p/c, téléchargées : `SEMGREP=0` pour le sauter), shellcheck, ruff | 2 à 3 min |
| `make afl` | AFL++ sur trois lecteurs (requête, chunked, comptes), `AFL_SECONDES` par cible (1 500 par défaut) | 25 min par cible |
| MemorySanitizer | à la main, § 4 (bibliothèques instrumentées à construire) | 30 min la première fois |

`make analyse SEMGREP=0` est joué par la CI (`.github/workflows/ci.yml`, accord du
propriétaire du 29/11/2026), après les preuves habituelles. Les versions des outils y sont
celles de `outils/analyse-versions.txt`, avec lesquelles la liste attendue a été faite :
paquets d'Ubuntu 24.04 (gcc-14, clang 18, cppcheck 2.13, binutils 2.42), ruff et flawfinder par
pip (version et empreinte fixées), shellcheck 0.11.0 (binaire publié, empreinte fixée).
Le même fichier note aussi la version complète de ces paquets (`paquet:gcc-14`,
`paquet:clang-18`, `paquet:clang-tidy-18`, `paquet:clang-tools-18`, `paquet:cppcheck`,
`paquet:binutils`), lue par `dpkg-query`. Ce sont celles du lanceur de la CI au 7 décembre
2026. `make analyse` affiche les versions trouvées et dit toute version différente, au début
et en cas d'échec (cause possible des écarts ; la liste attendue n'est jamais ajustée pour
passer). Un écart de paquet est un avertissement, écrit dans
`build/analyse/versions-ecarts.txt` : il ne fait pas échouer l'analyse à lui seul. Si
`dpkg-query` manque, ou si un paquet n'est pas installé, l'analyse dit « versions des paquets
non vérifiées » et continue. semgrep (réseau), MemorySanitizer et AFL++ restent hors CI.

### Lire le résultat de `make analyse`

Chaque outil écrit sa sortie brute dans `build/analyse/OUTIL.txt` (scan-build : un rapport
plist par fichier analysé dans `build/analyse/scan/`, binaire construit à part dans
`build/analyse/obj/` : `build/caster` n'est pas touché). Chaque relevé est ramené à une ligne « outil | fichier | règle »,
sans numéro de ligne (pour qu'une modification ailleurs dans le fichier ne change rien), et
compté. La liste obtenue est comparée à `outils/analyse-attendu.txt`, qui contient les relevés
déjà examinés (tous faux positifs, voir § 3) :

- « rien de nouveau ni de disparu » (code 0) : la liste est exactement celle de la dernière
  campagne ;
- « RELEVÉS NOUVEAUX » (code 1) : une règle, un fichier ou un nombre qui n'y était pas. À
  examiner : un vrai défaut se corrige (avec un essai) ; un faux positif s'écrit au § 3 et
  dans `outils/analyse-attendu.txt`, avec sa raison. On ne fait jamais taire un outil sans
  raison écrite ;
- « RELEVÉS ATTENDUS DISPARUS » (code 1 aussi) : une ligne de `outils/analyse-attendu.txt` qui
  ne se voit plus, ou en nombre différent (code corrigé ou déplacé) : la retirer ou la
  corriger. Cela fait échouer exprès : la liste attendue doit rester exacte, sinon un relevé
  nouveau pourrait un jour prendre la place d'un relevé corrigé sans que rien ne le dise.

`make analyse` échoue aussi (code 1, ligne « ÉCHEC : » qui dit pourquoi, gardée dans
`build/analyse/problemes.txt`) quand un outil ne fait pas son travail :

- outil absent. On peut sauter un outil exprès : `GCC_ANALYZER=0`, `SCAN_BUILD=0`,
  `CLANG_TIDY=0`, `CPPCHECK=0`, `FONCTIONS=0`, `FLAWFINDER=0`, `SEMGREP=0`, `SHELLCHECK=0`, `RUFF=0` ; il est
  alors dit « sauté », et ses lignes attendues ne sont pas comparées ;
- outil qui finit mal : code de sortie anormal, erreur de compilation (`error:`), construction
  de scan-build en échec, ou analyseur de clang en échec (`failures/`) ;
- sortie incomplète : scan-build doit rendre un rapport par fichier du binaire (29), semgrep
  doit lire tous les `.c` et `.h` de `src/`, `tests/` et `fuzz/` (85), cppcheck doit dire les
  fichiers qu'il lit ; un outil dont des relevés sont attendus et qui n'en rend aucun ;
- ligne de la sortie qui ressemble à un relevé mais que le script ne sait pas lire (chaque
  sortie est comptée deux fois : par un motif large et par le motif exact ; les deux nombres
  doivent être égaux, et les lignes non lues sont montrées). Une telle ligne est le plus
  souvent un avertissement ordinaire du compilateur (`-Wconversion`…, que `make normes`
  refuserait), une erreur, ou un format nouveau. C'est ce qui manquait à la première version : le motif des règles de
  clang-tidy n'admettait pas les majuscules, et les 253 relevés des règles `clang-analyzer-*`
  (`core.UndefinedBinaryOperatorResult`, `security.insecureAPI.strcpy`…) étaient perdus sans
  rien dire (§ 3.3) ;
- aucun outil lancé (tous sautés exprès ou absents) : rien n'a été vérifié, donc pas de
  « rien de nouveau ». Choix : un échec plutôt qu'un simple message, pour qu'un code 0 (dans
  la CI comme à la main) veuille toujours dire qu'au moins un outil a lu le code.

Les outils sont lancés avec `LC_ALL=C` et `LANG=C` : leurs messages ne sont pas traduits, et
les motifs de lecture (ceux de l'anglais) restent valables quelle que soit la langue de la
machine.

Fichier d'un relevé : celui que l'outil donne, sauf pour gcc `-fanalyzer`. Quand un relevé
naît dans une macro d'un en-tête, gcc le place à la ligne de la macro, dans le `.h` ; le
script le range sous le `.c` où la macro est employée (première note « in expansion of
macro » dans un `.c`), comme le fait déjà clang (scan-build, clang-tidy). Un relevé dans le
code d'un en-tête hors macro (fonction `static inline`) reste sous l'en-tête. flawfinder et
cppcheck lisent les en-têtes eux-mêmes : leurs relevés d'en-tête restent sous l'en-tête.

**Limite connue** : un relevé est compté par (outil, fichier, règle), sans le numéro de ligne
ni le message. Si, dans le même fichier, un relevé est corrigé et qu'un autre de la même
règle apparaît, le nombre ne change pas et rien n'est signalé. Le message ne sert pas de clé :
pour la règle la plus fréquente (`cert-err33-c`, 146 relevés), il est le même partout ; et une
clé avec le numéro de ligne changerait à chaque modification du fichier. Pour une règle rare,
regarder la sortie brute (`build/analyse/OUTIL.txt`) quand on modifie le fichier.

## 2. Réglages

| Outil | Version | Réglage |
|---|---|---|
| gcc `-fanalyzer` | gcc-14 | chaque fichier seul, options de `make normes` (sans `-Werror`), `-O2` |
| scan-build | clang 18 | vérificateurs par défaut, plus `security`, `optin.portability`, `valist` ; sans `security.insecureAPI.DeprecatedOrUnsafeBufferHandling` (§ 3.2) ; sur le binaire du caster (`src/`, 29 fichiers), construit dans `build/analyse/obj` |
| clang-tidy | 18 | `outils/clang-tidy.yaml` : `bugprone-*`, `cert-*`, `clang-analyzer-*`, `misc-*`, `performance-*`, `readability-misplaced-array-index` ; trois règles de pure forme retirées, et `clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling` comme dans scan-build (raisons dans le fichier) ; `_POSIX_C_SOURCE` admis. Pas de famille `security-*` dans clang-tidy 18. Sans `_FORTIFY_SOURCE` (avec, `snprintf` et `fprintf` deviennent des fonctions intégrées que `cert-err33-c` ne voit plus) |
| cppcheck | 2.13 | `--enable=all --inconclusive --std=c23`, `-j2` (cppcheck coupe alors sa règle `unusedFunction` ; elle n'est pas utilisée : même d'un seul travail, cppcheck 2.13 ne l'applique à aucune fonction marquée `[[nodiscard]]`, soit presque toutes celles du caster) |
| fonctions | binutils (`nm`, `readelf`) | fonctions non `static` du caster que le binaire n'emploie pas : chaque `.c` du binaire (`main.c` compris) puis des essais et du fuzz compilé seul par gcc-14 en `-O0` (chaque appel, même dans le fichier même, y garde sa relocation vers le nom de la fonction) ; une fonction définie (`nm`, type `T`) est employée si une relocation d'un objet du binaire la nomme (appel ou adresse prise). Sinon : « essais-seulement NOM » (un essai ou une cible de fuzz la nomme) ou « jamais-employee NOM ». La clé contient le nom de la fonction. Les fonctions `static` sont vues par `-Wunused` des compilateurs ; une fonction qui ne s'appelle qu'elle-même passerait pour employée ; les fonctions non `static` des essais et du fuzz ne sont pas vérifiées |
| flawfinder | 2.0.20 | tous les niveaux (1 à 5) |
| semgrep | 1.187 | règles publiques `p/c` du registre (atteint le 28/11/2026) ; les 85 fichiers `.c` et `.h` nommés un à un (donné en dossiers dans un dépôt git sans `.semgrepignore`, semgrep applique sa liste d'exclusion par défaut, qui contient `tests/`) |
| shellcheck | 0.11 | `tests/binaire.sh`, `banc/sondes/tout.sh`, `outils/analyse.sh`, `outils/afl.sh` |
| ruff | 0.16 | les 37 scripts Python (`banc/`, `banc/sondes/`, `tests/`, `outils/`) ; erreurs de syntaxe (`E9`) et pyflakes (`F` : nom non défini, import ou variable inutile…) ; sans `F403`/`F405` (`from sonde import *` des sondes, voulu). Les règles de style de ruff ne sont pas demandées |
| MemorySanitizer | clang 18 | les 16 essais unitaires, bibliothèques instrumentées (§ 4) |
| AFL++ | 4.09c (clang 17) | cibles libFuzzer `fuzz_requete`, `fuzz_chunked`, `fuzz_comptes`, ASan + UBSan, dictionnaires de `fuzz/`, graines : corpus de libFuzzer |

## 3. Relevés et décisions

Bilan : **3 vrais défauts** (corrigés, avec essai ; le 3ᵉ trouvé après la relecture
indépendante, § 3.3), une retouche de forme demandée par clang-analyzer, tout le reste faux
positif ou sans conséquence. Chaque relevé de la liste attendue a été examiné.

### 3.1 Vrais défauts

1. **scan-build, `src/acces/shacrypt.c` (calcul SHA-crypt)** : « valeur indéterminée »
   (2 relevés). Si une étape de libcrypto échoue (`EVP_DigestFinal_ex`), les tampons A et DP
   restent non écrits, puis sont lus : une boucle dépend de `16 + A[0]`. Le résultat est jeté
   (le calcul rend faux, la vérification refuse), mais lire des octets non écrits n'est pas
   admis. Corrigé : tampons mis à zéro. Essai : `essai_shacrypt_echec_libcrypto`
   (`tests/test_auth.c`) fait échouer libcrypto à la 1ʳᵉ, 2ᵉ, … 5ᵉ étape ; sous valgrind et
   MemorySanitizer, l'ancien code est signalé. Règle de mutation « VG A mis à zéro »
   (`outils/mutations-shacrypt.py`, jouée sous valgrind).
2. **cppcheck, `tests/test_rtcm.c`** (`unreadVariable`) : la longueur de la seconde trame
   d'essai était calculée mais pas vérifiée. Vérification ajoutée.
3. **clang-tidy (clang-analyzer), `tests/test_config.c`**
   (`core.UndefinedBinaryOperatorResult`, « l'opérande gauche de `==` est une valeur
   indéterminée ») : si la lecture d'un des deux fichiers ou l'allocation échouait,
   `charger_concatenation` rendait faux sans écrire `*cfg`, puis l'essai lisait `c.listen`.
   Défaut de l'essai seulement (le caster n'est pas touché), sans effet tant que les fichiers
   d'essai se lisent. Corrigé : `*cfg` est toujours écrit (vide), comme le fait déjà
   `config_lire_fichier`. L'échec reste signalé par `VERIFIE`. Preuve : la même lecture
   indéterminée remise dans un essai fait échouer `make analyse` (relevé nouveau).

Retouche demandée par clang-analyzer, faite : `optin.performance.Padding` sur `struct champ`
(`src/config/config.c`, 11 octets de remplissage, 3 au mieux) : membres rangés du plus grand au
plus petit. Les tableaux de champs sont écrits avec les noms des membres (macros `CHAMP`,
`SPECIAL`) : l'ordre ne change rien d'autre.

Retouche demandée par ruff, faite : 3 `import time` inutiles retirés des sondes (`p9.py`,
`p10.py`, `p18.py`).

Retouches de forme demandées par cppcheck, faites (aucun effet sur le code produit) : noms de
paramètres alignés entre déclaration et définition (`ban_purger`, `yaml_liberer`,
`config_resumer`), `const` sur trois variables d'essai, une variable d'essai renommée (elle
masquait une fonction), une portée réduite dans `fuzz/fuzz_auth.c`.

### 3.2 Faux positifs

**gcc `-fanalyzer`** (1)

- `src/config/config.c`, `avertir` : « fuite de `copie` ». La copie est rangée dans
  `cfg->avertissements`, libérée par `config_liberer` ; l'analyseur perd sa trace dans le
  tableau. Valgrind et ASan (fuites comptées comme erreurs) ne voient aucune fuite.

**scan-build** (47 au premier passage, 0 avec le réglage de `make analyse`)

- 43 `memcpy` et 4 `vsnprintf` : « bornes non sûres ». Ce vérificateur demande `memcpy_s` et
  `vsnprintf_s` (annexe K de C11), absentes de la glibc. Il ne vérifie pas les bornes ; il est
  retiré du réglage. Les 45 `memcpy` de `src/` ont été relus un à un : chacun est borné par un
  test juste avant (taille du tampon) ou par une allocation de la même taille.

**clang-tidy** (176 avec le réglage final ; au premier passage, 35
`bugprone-multi-level-implicit-pointer-conversion` et 29 `_POSIX_C_SOURCE`, retirés du réglage,
§ 2, puis, vus après la relecture indépendante, 243
`clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling`, retirés pour la même
raison que dans scan-build : 85 dans `src/`, 158 dans `tests/` et `fuzz/`, tous des appels de
`memcpy`, `memset`, `snprintf`, `fprintf`… pour lesquels il demande les fonctions `_s` de
l'annexe K)

- `clang-analyzer-security.insecureAPI.strcat` (8, `test_yaml.c`, règle nommée
  `insecureAPI.strcpy` par clang-tidy) : les mêmes 8 `strcat` que flawfinder ci-dessous, relus
  un à un : imbrication (`YAML_PROFONDEUR_MAX` = 16 : au plus 39 octets dans 256, 33 dans 256,
  404 dans 2 048, 30 dans 256) et troncature UTF-8 (au plus 511 octets dans 600) ; ASan et
  valgrind passent sur ces essais.

- `cert-err33-c` (146 : 76 dans `src/`, 70 dans `tests/` et `fuzz/`) : valeur rendue par
  `fprintf` (60 dans `src/`) ou `snprintf` (16) non lue. `fprintf` : messages sur la sortie
  d'erreur ou le résumé, rien à faire si l'écriture échoue. `snprintf` : les 16 ont été relus ;
  chaque tampon est dimensionné pour son contenu (date : 29 caractères ; adresse : 63 ; préfixe
  du journal : 88) ou la coupure est voulue et bornée (messages d'erreur, `avertir`,
  `nommer` : texte d'un message seulement).
- `bugprone-sizeof-expression` (6 : `bannissement.c`, `sessions.c`, `yaml.c`, `quota.c`,
  `service.c` ×2) : `sizeof *p` où `p` est un tableau de pointeurs (`struct x **`) : c'est bien
  la taille d'un pointeur qui est voulue.
- `misc-no-recursion` (7 : `yaml.c` ×4, `fuzz_yaml.c`, `test_yaml.c` ×2) : le lecteur YAML
  est récursif ; sa profondeur est bornée (`YAML_PROFONDEUR_MAX`, vérifiée à la création de
  chaque nœud, `noeud_nouveau`).
- `performance-no-int-to-ptr` (2, `comptes.c`) : `(char *)(uintptr_t)nom` pour une clé de
  recherche (`bsearch`) jamais écrite ; ôter `const` sans `-Wcast-qual`.
- `bugprone-implicit-widening-of-multiplication-result` (3 : `config.c` `7 * 86400`,
  `test_rtcm.c`, `test_tampon.c`) : petites constantes, pas de dépassement.
- `bugprone-not-null-terminated-result` (2, `test_chunked.c`) : tampon d'essai passé avec sa
  longueur, pas comme chaîne.
- `bugprone-narrowing-conversions` (2, `test_yaml.c`) : `cond ? c1 : c2` entre deux `char`
  (promus en `int` puis rendus à `char`).

**cppcheck** (10 restants)

- `memleak` (7) : `connexion.c` (la connexion est chaînée dans `s->connexions`, libérée à la
  fermeture) ; `test_chunked.c`, `test_rtcm.c`, `test_sourcetable.c`, `test_yaml.c` (le
  `return` signalé est celui de `if (p == nullptr)` : rien à libérer) ; `fuzz_proxy.c`,
  `fuzz_rtcm.c` (avant un `abort()` voulu de l'oracle). Valgrind et ASan comptent les fuites
  comme erreurs : aucune.
- `returnImplicitInt` (`filtre.c`) : cppcheck ne connaît pas la macro `json_object_foreach` de
  jansson.
- `unusedStructMember` (`filtre.c`) : `max_align_t alignement` sert à aligner l'union, pas à
  être lu.
- `nullPointerRedundantCheck` (`harnais.c`) : `obtenu != nullptr && attendu != nullptr ? … :
  obtenu == attendu` ; cppcheck lit mal le `?:`.

**flawfinder** (358 relevés)

Outil de repérage lexical : il signale chaque usage de fonctions « à surveiller », sans
analyse. Lus par famille :

- niveau 4 (16) : `printf` dans les attributs `[[gnu::format(printf, …)]]` (le mot seul est
  vu) ; `vsnprintf` des fonctions à format, dont tous les appels sont vérifiés par
  `-Wformat=2` (dont `-Wformat-nonliteral`) ; `syslog` est un nom de champ (`cfg->syslog`) ;
  deux `snprintf` d'essai à format fixe ;
- `strcat` (8) et `sprintf` (1), essais YAML : tampons de 256 à 65 556 octets, contenu borné
  par `YAML_PROFONDEUR_MAX` ou `YAML_ELEMENTS_MAX` (relu : au plus 36 873 octets pour le plus
  grand) ;
- `open`, `fopen`, `mkstemp` (6) : `fichier.c` ouvre avec `O_NONBLOCK` puis vérifie un fichier
  ordinaire (`fstat`) ; le journal (`journal.c`) est ouvert à un chemin choisi par
  l'administrateur dans `caster.yaml`, comme l'ancien caster ; le reste est dans les essais ;
- `read` (1, `fichier.c`) : boucle bornée à `taille_max + 1` ;
- `char` (tableaux, 144), `memcpy` (72), `strlen` (110) : relevés génériques ; les `memcpy` de
  `src/` relus un à un (scan-build ci-dessus) ; les bornes sont aussi vérifiées par
  `_FORTIFY_SOURCE=3`, ASan et les 11 cibles de libFuzzer.

**semgrep** (0) : 0 relevé sur les 85 fichiers `.c` et `.h` (règles p/c). Au premier passage,
semgrep n'avait lu que 67 fichiers : donné en dossiers, à l'intérieur d'un dépôt git qui n'a
pas de fichier `.semgrepignore`, il applique sa liste d'exclusion par défaut, qui contient
`tests/` (18 fichiers sautés). Hors dépôt git (copie faite par `git archive`), les 85 sont
lus. Vérifié le 29/11/2026 avec semgrep 1.187 (`--verbose` : « semgrepignore_patterns_match »).
Les fichiers sont maintenant nommés un à un (85 lus dans les deux cas), et leur nombre est vérifié. `src/config/config.c`
n'est lu qu'en partie (lignes 615 et suivantes : tableau de macros `CHAMP(…)`).

**shellcheck** (3)

- SC2016 (2, `tests/binaire.sh`) : `'$y$…'` et `'$1$…'` entre apostrophes exprès (texte
  littéral d'empreinte).
- SC2059 (1, `tests/binaire.sh`, `sans_fuite`) : le contenu est un format printf, par contrat
  (commentaire de la fonction).

**ruff** (1, après retrait des 3 imports inutiles des sondes)

- F401 (`banc/sondes/sonde.py`, `re`) : importé pour les sondes, qui font `from sonde import *`
  et s'en servent (`p9.py`).

**fonctions** (6, toutes « essais-seulement », relues une à une ; aucune « jamais-employee »)

- `ban_coherente` (`test_bannissement.c`) et `shacrypt_nb_calculs` (`test_auth.c`,
  `test_comptes.c`) : faites pour les essais (cohérence interne de la table des
  bannissements ; nombre de calculs d'empreinte, qui prouve qu'un calcul factice a lieu),
  comme le dit leur en-tête ;
- `yaml_chercher` (`test_yaml.c`, `fuzz_yaml.c`), `filtre_regle` (`test_filtre.c`,
  `fuzz_filtre.c`), `quotas_compte` (`test_adresse.c`), `blocklist_quota_texte`
  (`test_blocklist.c`) : fonctions de l'interface du module que le caster n'appelle pas (il
  passe par une autre fonction du même module), gardées parce qu'un essai ou une cible de
  fuzz les vérifie.

Elles restent dans le binaire (quelques centaines d'octets). Une fonction nouvelle employée
seulement par les essais apparaît sous son nom : relevé nouveau, à examiner.

### 3.3 Relecture indépendante de la PR 9

Une relecture par un un agent indépendant a trouvé, en refaisant les essais, que `make analyse`
pouvait passer sans avoir tout vu. Corrigé, et chaque correction prouvée en la cassant exprès
dans une copie du dépôt (`git archive`) :

| Constat | Correction | Preuve |
|---|---|---|
| motif des règles de clang-tidy sans majuscules : les 253 relevés `clang-analyzer-*` perdus | motif `[A-Za-z0-9._,-]` ; tous les motifs du script relus ; chaque sortie comptée par un motif large et le motif exact | lecture indéterminée remise dans un essai : `make analyse` échoue (relevé nouveau) |
| outil absent, en échec ou muet : passe sans rien dire ; relevés disparus sans effet | échec dans chacun de ces cas (§ 1) ; `VARIABLE=0` pour sauter exprès | faux outils (plantage, code 1 ou 2, sortie vide, format inconnu) et outil absent : échec ; `RUFF=0` : « sauté », vert |
| construction de scan-build en échec : « No bugs found » ; `build/caster` refait en silence | code de la construction vérifié, un rapport par fichier exigé (29) ; construction à part dans `build/analyse/obj` | erreur de compilation (`-Werror`, clang seul) glissée dans `src/` : échec ; `build/caster` inchangé après `make analyse` |
| semgrep ne lisait pas `tests/` (dans un dépôt git) | fichiers nommés un à un, nombre vérifié (85) | 85 lus, 0 relevé |
| `make afl` : code d'afl-fuzz ignoré (« 0 plantage » même si afl-fuzz s'arrête) ; `make -s -p` refaisait `build/caster` | code vérifié, `fuzzer_stats` et des exécutions exigés ; `make -pq` | faux afl-fuzz qui s'arrête (code 1), ou qui sort à 0 sans rien faire : `make afl` échoue ; vraie campagne de 60 s sur deux cibles : passe, sans construire `build/caster` |
| `tests/test_config.c` : valeur indéterminée lue | § 3.1, défaut 3 | |
| scripts de mutation : compilation impossible ou valgrind absent comptés « TUÉE » | erreur du script, jamais « TUÉE » (`mutations-shacrypt.py`, `mutations-xcrypt.py` ; `mutations-acces.py` le faisait déjà) ; `mutations-memoire.py`, qui ne sortait jamais en erreur, sort en code 1 sur une compilation impossible, un outil absent, une référence qui ne passe pas ou une survie non admise (survies admises écrites dans le script, avec leur raison) | mutation qui ne compile pas : « ERREUR », code 1 ; règle qui ne retire rien : code 1 ; valgrind absent : arrêt, code 1 ; toutes les règles restent tuées (11 et 20) ; `mutations-memoire.py` (test, asan, valgrind ; 1 h 45) : 13 règles, résultats attendus, code 0 |
| `tests/test_auth.c` : remplacement de `EVP_DigestFinal_ex` supposé, commentaire « POSIX » pour `RTLD_NOLOAD` | commentaire corrigé (extension de la glibc) ; l'essai vérifie que le remplacement a lieu (au moins 5 appels, puis arrêt au n-ième) | remplacement retiré : l'essai échoue, message clair |
| clé (outil, fichier, règle) sans message | limite écrite au § 1 | |

### 3.4 Étape 5 : module des événements (01/12/2026)

Code nouveau : `src/evt/evt.c`, `src/evt/prise.c`, `src/ntrip/evenements.c`, leurs branchements
dans `src/ntrip/` et `src/config/config.c`, `tests/test_evt.c`, `fuzz/fuzz_evt.c`. Au premier
passage, 7 relevés de gcc `-fanalyzer` et 1 de cppcheck dans `tests/test_evt.c`, examinés :

- **corrigés dans l'essai** (défauts de l'essai, pas du caster) : un descripteur de prise non
  fermé quand le chemin d'essai est trop long (`analyzer-fd-leak`, réel) ; les deux bouts d'un
  tube non fermés si `bind` échoue (`analyzer-fd-leak`, réel) ; `accept` et `listen` sur un
  descripteur peut-être invalide, `pipe` non vérifié avant usage (`analyzer-fd-use-without-check`,
  `analyzer-use-of-uninitialized-value`, `analyzer-fd-phase-mismatch` : l'essai continuait après
  un échec) ; `VERIFIE(!"texte")` lu par cppcheck comme une conversion de chaîne
  (`incorrectStringBooleanError`) : remplacé par une condition nommée ;
- `analyzer-fd-type-mismatch` (« accept sur une prise qui n'est pas en flux ») : faux, une prise
  `SOCK_SEQPACKET` accepte des connexions ; disparu avec les corrections ci-dessus.

Relevés restants, tous examinés (inscrits dans `outils/analyse-attendu.txt`) :

- `cert-err33-c` (clang-tidy) : valeur rendue par `snprintf` non lue. `src/evt/evt.c` (5) :
  texte d'une adresse (46 octets au plus dans 64), heure de secours (24 dans 25), dossier du
  fichier des clés (3 : une coupure ne changerait que le dossier passé à `fsync`, qui n'est
  qu'une précaution ; le chemin du fichier temporaire, lui, est vérifié) ; `src/evt/prise.c`
  (3) : dossier de la prise, 107 octets au plus dans 108 ; `src/ntrip/evenements.c` (1) : nom
  du caster, vérifié à 32 caractères au plus par la configuration, dans 33 ;
  `src/config/config.c` (+1) : `fprintf` du résumé (`--resume`) ; essais et fuzz (14) :
  `snprintf` de chemins et de textes d'essai, `memset`.
- flawfinder : tampons `char` de taille fixe, `strlen` sur des chaînes terminées, `memcpy` de
  longueurs vérifiées juste avant (relus un à un) ; `open` (3, `evt.c`) : fichier des clés
  ouvert avec `O_NOFOLLOW`, puis `fstat` (fichier ordinaire, propriétaire, droits, taille),
  fichier temporaire créé avec `O_CREAT | O_EXCL | O_NOFOLLOW` et 0600, dossier ouvert pour
  `fsync` seulement ; `read` (1, `evt.c`) : borné à 256 octets ; `chmod` (niveau 5) et `access`
  (niveau 4) : dans l'essai seulement, sur son propre dossier temporaire (une course n'y a pas
  de sens). Les nombres de `src/ntrip/` changent par les lignes ajoutées (appels des
  événements) : mêmes familles.

### 3.5 Étape 5 : caster-nats, retouches de la PR 19 (01/12/2026)

Code nouveau : `src/nats/caster_nats.c`, `src/nats/relais.c`, `tests/test_relais.c`,
`fuzz/fuzz_relais.c` ; `src/evt/` et `src/ntrip/evenements.c` retouchés (HMAC préparé, compteur
des jetés). Les en-têtes de nats.c sont lus en `-isystem` (`outils/analyse.sh`) : seuls nos
fichiers sont jugés. Au premier passage, examinés :

- **corrigés** : `bugprone-assignment-in-if-condition` (`relais.c`, affectation d'un `strdup`
  dans un `else if`) : réécrit en deux instructions ; flawfinder « race chmod » (niveau 5,
  `caster_nats.c`) : la prise recevait ses droits 0600 par `chmod` sur son chemin juste après
  `bind`. Le dossier 0700 rendait cet instant sans danger, mais la prise est maintenant créée
  directement en 0600 (`umask(0177)` le temps du `bind`) ; un essai vérifie ses droits
  (`tests/caster_nats.py`, « prise en 0600 ») : il a d'ailleurs attrapé un premier essai de
  correction faux (`umask(077)` donnait 0700).
- **corrigé après la relecture de la PR 20** (fil de publication à part) : un indicateur
  `fil` écrit mais jamais relu (`clang-analyzer-deadcode.DeadStores`, cppcheck
  `redundantAssignment`) : aucun saut vers la sortie d'erreur n'existe après la création du fil,
  l'indicateur et son chemin sont retirés.
- restants, faux positifs : `bugprone-sizeof-expression` (`relais.c`, `sizeof *f->cases` d'un
  tableau de pointeurs : voulu, comme les 6 du § 3.2) ; `cert-err33-c` (4, `test_relais.c`) :
  `snprintf` de textes d'essai bornés ; flawfinder : `printf`/`vsnprintf` de `dire`
  (`caster_nats.c`, fonction à format marquée `[[gnu::format]]`, appels vérifiés par
  `-Wformat=2`) ; `umask` (2, l'appel et sa remise) : c'est la protection ci-dessus ; `open` et
  `read` (`relais.c`) : fichier des identifiants ouvert avec `O_NOFOLLOW`, vérifié par `fstat`
  (ordinaire, propriétaire, 0600), lu au plus 1 025 octets ; `chmod` dans l'essai sur son propre
  dossier temporaire ; tampons `char`, `strlen`, `memcpy` relus (longueurs vérifiées juste
  avant : chemin de la prise contre `sun_path`, sujet de 57 octets au plus dans 64).

### 3.6 Étape 5 : totaux de rovers (01/12/2026)

Code nouveau : `src/evt/totaux.c`, `tests/test_totaux.c`, `fuzz/fuzz_totaux.c` ;
`src/ntrip/evenements.c` et `connexion.c` retouchés (période, GGA). Au premier passage :

- **corrigés** : `cert-err33-c` (4) : `snprintf` du texte d'un coin de case
  (`totaux.c`, 2) et de la GGA d'essai (`test_totaux.c`) : valeur lue, texte vidé s'il était
  coupé ; heure de secours (`evenements.c`) : copie d'un texte fixe dont la taille est vérifiée à
  la compilation (`static_assert`). `make normes` a aussi refusé le point d'entrée de la cible de
  fuzz sans sa mention `nodiscard: non` : ajoutée. Le fuzz a trouvé un `qsort` sur une table
  vide (pointeur nul, comportement non défini) : corrigé, cas gardé en graine.
- restants, faux positifs relus : flawfinder, tampons `char` de taille fixe (textes des coins,
  16 octets pour 10 au plus ; période, 25 octets ; GGA d'essai), `strlen` sur des chaînes
  terminées, `memcpy` (2, `evenements.c`) de 25 octets entre deux tampons de 25 octets (période)
  et du texte fixe de l'heure de secours.

Après la relecture de la PR 26 (identité, une case par identité, table de hachage, calcul en
entiers) : un `cert-err33-c` de plus (`snprintf` de la boucle des bords, `test_totaux.c`) : valeur
lue ; flawfinder, mêmes familles (tampons `char` de la table des identités d'essai, texte du
coin) ; `src/ntrip/evenements.c` perd un tampon (champs de connexion retirés). Le fuzz a trouvé
une table qui refusait de grandir quand la limite n'est pas une puissance de 2 : corrigé, cas
gardé en graine (`fuzz/graines/totaux-table-max.bin`).

### 3.7 Relecture du 02/12/2026 : journaux et événements

`src/journal/journal.c`, `src/ntrip/connexion.c`, `src/ntrip/evenements.c`, `src/config/config.c`
et leurs essais retouchés. Aucun vrai défaut ; faux positifs relus :

- `cert-err33-c` (1 de plus, `connexion.c`) : `snprintf` du texte fixe `***` (4 octets) dans un
  tampon de 256 octets, pour le 3ᵉ mot masqué, comme celui du 2ᵉ mot déjà dans la liste ;
- flawfinder : `memcpy` d'un caractère UTF-8 dont la longueur (2 à 4) vient d'être vérifiée
  contre la place restante (`journal.c`) et de `***` après un échappement borné à la taille du
  tampon moins 4 (`connexion.c`) ; `strlen` sur des chaînes terminées (`connexion.c`, 2 de plus ;
  `test_config.c` et `test_reponse.c`, 1 de plus chacun) ; un tampon `char` de taille fixe de
  plus (`test_reponse.c`).
- relecture de la PR 31, contrôle des rovers (`acces.c`) : `memcpy` des 4 octets de `***` en tête
  d'un tampon de 408 octets, l'échappement qui suit étant borné à la place restante ; `strlen` sur
  des chaînes terminées (2 de plus : point de montage après le dernier `@`, copie du chemin
  effacée à la fermeture).

### 3.8 Relecture du 02/12/2026 : clients lents, sourcetable partagée

`src/ntrip/connexion.c`, `src/ntrip/reponse.c` et `tests/test_reponse.c` retouchés. Au premier
passage :

- **corrigés** : « fonctions », `reponse_sourcetable` n'était plus appelée que par les essais (le
  service envoie les en-têtes puis le corps partagé) : retirée du caster, l'assemblage est fait
  dans l'essai ; cppcheck `memleak` (corps de la sourcetable mis en cache, que cppcheck croyait
  perdu) : la construction du cache a sa propre fonction (`table_servie_prendre`), le relevé
  disparaît ; `analyzer-null-argument` et `clang-analyzer-core.NonNullParamChecker` (4 chacun,
  `test_reponse.c` : réponse lue après une allocation refusée) : l'essai s'arrête si la mémoire
  manque.
- restants, faux positifs relus : flawfinder, tampons `char` de taille fixe (en-têtes de la
  réponse, 512 octets, longueur rendue par `snprintf` vérifiée : `connexion.c`, un de plus ;
  `reponse.c`, un de moins ; `test_reponse.c`, deux de plus) et `memcpy` de longueurs calculées
  juste avant (`reponse.c`, un de moins ; `test_reponse.c`, deux : en-têtes puis corps dans un
  tampon alloué à leur somme).

### 3.9 Relecture du 02/12/2026 : accès (bannissement, `::ffff:`, quota IPv6)

`src/net/adresse.c`, `src/acces/blocklist.c`, `src/acces/bannissement.c`, `src/ntrip/connexion.c`
et leurs essais retouchés. Aucun vrai défaut ; seuls des comptes de flawfinder changent, relus :
`memcpy` de 4 ou 8 octets entre deux tampons d'adresse de 16 octets (`adresse.c`, 5 de plus :
`adresse_normaliser` et `adresse_cle`, dont les 3 venus de `bannissement.c` ; `blocklist.c`, 2 de
plus) et tampons de taille fixe de 4 octets pour ces copies (`adresse.c` 2 de plus, `blocklist.c`
1 de plus, `bannissement.c` 1 de moins ; `test_adresse.c` 2 de plus ; `fuzz_proxy.c` 1 de plus :
16 octets nuls de comparaison).

### 3.10 Relecture du 02/12/2026 : essais ajoutés

Essais nouveaux : `tests/test_journal.c`, `tests/test_bornes.c` ; `tests/test_totaux.c` retouché.
Au premier passage :

- **corrigés** (dans les essais) : `cert-err33-c` (8, `snprintf` dont la valeur n'était pas
  lue : vérifiée) ; `bugprone-implicit-widening-of-multiplication-result` (produit fait en
  `size_t`) ; cppcheck `memleak` (tampon alloué remplacé par un tampon statique) et
  `knownConditionTrueFalse` (`static_assert` du seuil remplacé par une vérification à
  l'exécution) ; flawfinder `umask` et `getenv` (plus employés : dossier temporaire sous `/tmp`
  comme les autres essais, droits du journal vérifiés par masque).
- restants, faux positifs relus : flawfinder, tampons `char` de taille fixe des textes d'essai
  (6 et 6), `memcpy` d'un texte dans un tampon alloué à sa taille (`test_bornes.c`) et d'un
  échappement de 1 ou 4 octets vérifié contre la taille juste avant (`test_journal.c`),
  `strlen` sur des chaînes terminées (4).

### 3.11 Étape 6 : NEAR (02/12/2026)

Code nouveau : `src/commun/gga.c` (lecteur de GGA commun, sorti de `totaux.c`), `src/near/near.c`,
`src/ntrip/near.c`, `tests/test_near.c`, `tests/charge_near.c`, `fuzz/fuzz_near.c` ;
`diffusion.c`, `connexion.c`, `evenements.c`, `interne.h` retouchés. Au premier passage :

- **corrigés** : `clang-analyzer-core.NullDereference` et scan-build (même endroit,
  `src/ntrip/near.c`, `indexer`) : le tableau des candidates n'est alloué que s'il en a été
  compté ; l'analyseur ne sait pas que le second parcours en trouve autant que le premier. Le
  second parcours s'arrête maintenant au nombre compté (et ne commence pas pour 0) ;
  `misc-no-recursion` (2, `near.c`) : construction et recherche de l'arbre k-d écrites sans
  récursion (piles bornées à 130 tranches : chaque tranche est coupée en son milieu, profondeur
  64 au plus) ; `performance-no-int-to-ptr` (essais) : bases factices remplacées par des adresses
  réelles ; fuites (`clang-analyzer-unix.Malloc`, `memleak`) sur les sorties d'erreur de
  `tests/charge_near.c` et dans `tests/test_near.c` : libérées, ou tableau statique.
- restants, faux positifs relus : `fonctions`, `essais-seulement near_chercher_lineaire` : le
  parcours de toute la table, référence des essais (`test_near.c`), du fuzz (`fuzz_near.c`) et
  de la mesure de charge, que le caster n'appelle pas (il passe par l'index) ; flawfinder,
  `memcpy` (2) : `gga.c` (nombre de 15 octets au plus, longueur vérifiée juste avant, dans un
  tampon de 16) et `diffusion.c` (trame 1005/1006 copiée seulement si sa longueur tient dans le
  tampon de 64 octets) ; tampons `char` de taille fixe (champs de la GGA, minutes écrites puis
  relues, événement `rover.bascule` : empreintes de 65 octets, comme les autres événements ;
  trame de position de la base dans `interne.h`) ; `strlen` sur des chaînes terminées (essais,
  `rover.bascule`). `src/evt/totaux.c` perd un tampon `char` (passé dans `gga.c`).

Total : 838 relevés (gcc 1, scan-build 0, clang-tidy 205, cppcheck 10, flawfinder 611,
fonctions 7, shellcheck 3, ruff 1 ; semgrep sauté, `SEMGREP=0`), tous examinés.

### 3.8 Étape 6 : VBS (02/12/2026)

Code nouveau : `src/near/vbs.c`, `src/ntrip/vbs.c`, `tests/test_vbs.c`, `fuzz/fuzz_vbs.c` ;
`service.c` (adresses VBS, plus de ligne « VBS non servi »), `diffusion.c`, `near.c`,
`connexion.c`, `config.c` retouchés. Au premier passage :

- **corrigés** : `cert-err33-c` (6, `vbs.c`) : `snprintf` de textes dont la taille est prévue pour
  le contenu le plus long (port, hôte de la configuration, numéros) : `(void)` et la raison en
  commentaire ; `constVariablePointer` (cppcheck) : pointeur rendu `const` ;
  `essais-seulement vbs_reponse_init` : la connexion sortante l'appelle maintenant ;
  `clang-analyzer-security.insecureAPI.strcpy` (3) et flawfinder `strcpy`/`strcat` (essais) :
  textes d'essai construits par `snprintf` bornés. Avant l'analyse, la relecture du code a
  trouvé une lecture de mémoire libérée possible (fin du serveur reçue avec des octets qui
  ferment la connexion) : corrigée (`lire` dit si la connexion vit encore).
- restants, faux positifs relus : flawfinder, `memcpy` (`vbs.c`, adresse rendue par
  `getaddrinfo`, longueur vérifiée contre `sockaddr_storage` juste avant) ; `strlen` (`near/vbs.c`,
  hôte de la configuration, borné à 253 avant usage ; essais) ; tampons `char` de taille fixe
  (ligne de la réponse, chemin, hôte, requête, nom de la base VBS ; `interne.h` : hôte et chemin
  de la connexion sortante). `service.c` perd un `cert-err33-c` (ligne « VBS non servi »
  retirée).

Total : 852 relevés (gcc 1, scan-build 0, clang-tidy 204, cppcheck 10, flawfinder 626,
fonctions 7, shellcheck 3, ruff 1 ; semgrep sauté), tous examinés.

### 3.12 X-Forwarded-For : le dernier en-tête est cru (02/12/2026)

`src/ntrip/connexion.c` et `src/ntrip/interne.h` : le tampon de l'adresse lue dans `X-Forwarded-For`
(`ADRESSE_TEXTE_MAX` octets, rempli par `http_xff_dernier`, borné) passe d'une variable locale à la
connexion, pour être appliqué à la fin des en-têtes : flawfinder compte un tampon `char` de moins
dans `connexion.c` et un de plus dans `interne.h`, même tampon, même borne.

### 3.13 VBS : résolution hors de la boucle, toutes les adresses (02/12/2026)

`src/ntrip/vbs.c` (résolution des noms par un fil à part, toutes les adresses essayées et
exemptées du quota), `src/ntrip/service.c` (lecture séparée des exemptions retirée : faite par
`vbs.c`), `src/ntrip/interne.h`, nouveau `tests/resolveur.c` (résolveur d'essai chargé devant la
libc). Relevés, tous relus, faux positifs :

- flawfinder `read` (`vbs.c`) : un octet lu du tube du fil de résolution dans un `char` ;
- flawfinder tampon `char` : `interne.h` en compte un de plus (requête gardée par la connexion
  sortante pour l'adresse suivante, `VBS_REQUETE_MAX` octets, remplie par `vbs_requete`, bornée) ;
  `service.c` un de moins (texte de l'adresse exemptée, passé à `vbs.c`, même taille
  `ADRESSE_TEXTE_MAX`) ; `cert-err33-c` (`service.c`) : un `snprintf` de moins, parti avec lui ;
- `tests/resolveur.c` : `getenv` (durée d'attente d'essai, lue par `strtol`) ; `memcpy` (adresse
  de taille connue copiée dans un `sockaddr_storage` ; chemin d'une prise Unix, taille vérifiée à
  la compilation par `static_assert`).

### 3.14 NEAR4 : filtre RTCM et conversion MSM7 vers MSM4 (02/12/2026)

`src/rtcm/msm.c`, `src/rtcm/filtre.c`, `src/ntrip/diffusion.c`, `tests/test_msm.c`,
`fuzz/fuzz_msm.c` (`make analyse SEMGREP=0`) :

- **corrigé** (dans l'essai) : `clang-analyzer-core.UndefinedBinaryOperatorResult`
  (`test_msm.c`) : si la conversion du premier vecteur échouait, l'essai lisait quand même la
  sortie ; il s'arrête maintenant sur cet échec.
- `cert-err33-c` : un de moins dans `service.c` (le `fprintf` « filtre(s) RTCM lu(s), non
  appliqué(s) » est retiré).
- restants, faux positifs relus : `bugprone-sizeof-expression` (`diffusion.c`, `sizeof *t` du
  tableau de pointeurs des filtres : voulu, comme ceux du § 3.2) ; flawfinder, tampons de taille
  fixe `RTCM_TRAME_MAX` (trame convertie dans `diffusion.c`, trames de l'essai et de la cible de
  fuzz), toujours remplis avec leur borne (`rtcm_msm7_vers_msm4` reçoit la taille du tampon) ;
  `memcpy` de l'essai et du fuzz : longueurs bornées par ces tampons (`n` ≤ 1 023 octets).

### 3.15 Masquage du journal, suites de la relecture de la PR 31 (02/12/2026)

`tests/test_reponse.c` : clang-tidy `misc-misleading-bidirectional` sur la chaîne d'essai `trompeurs`, qui
contient exprès, écrits en octets échappés, les séparateurs U+2028/2029 et les contrôles bidirectionnels
que `journal_echapper` doit échapper : c'est l'entrée de l'essai, jamais affichée telle quelle. Faux
positif voulu.

### 3.16 Relecture de la PR 29 : `::ffff:` dans `caster.yaml` (02/12/2026)

`prefixe_lire` (`src/net/adresse.c`) ramène `::ffff:a.b.c.d/n` (n ≥ 96) au préfixe IPv4 : deux
`memcpy` de 4 octets de plus entre le tableau d'octets de 16 du préfixe et un tampon de 4 octets
(`v4`, taille fixe), comme `adresse_normaliser`. Relus : bornes constantes, sans défaut
(`adresse.c` : 14 `memcpy`, 7 tampons de taille fixe ; 15 `memcpy` avec l'avertissement ci-dessous).

Avertissement pour un préfixe IPv6 de moins de /96 (`prefixe_ipv6_court`, même PR) : un `memcpy` de
plus dans `adresse.c`, de la taille exacte du tableau d'octets du préfixe (`sizeof p.octets`) vers
une structure du même type : borné par construction, faux positif relu.

### 3.17 Étape 7 : page des métriques (02/12/2026)

Code nouveau : `src/admin/metriques.c`, `src/ntrip/admin.c`, `tests/test_metriques.c`,
`tests/prometheus.h`, `fuzz/fuzz_metriques.c` ; `connexion.c`, `evenements.c`, `diffusion.c`,
`reponse.c`, `service.c`, `config.c` retouchés (une ligne par point de comptage). Au premier
passage :

- **corrigés** : `cert-err33-c` (`snprintf` d'un code HTTP dans `metriques.c` ; `fprintf` et
  `snprintf` de `test_metriques.c`) : valeur ignorée exprès, écrite `(void)` ;
  `bugprone-not-null-terminated-result` (2, `metriques.c`) : `memcpy` de 2 et 4 octets dans un
  tampon d'échappement non terminé par nature, remplacés par des affectations ;
  `clang-analyzer-optin.core.EnumCastOutOfRange` (`test_metriques.c`, valeur 42 donnée exprès à
  un `enum`) : l'essai passe `MX_TYPES`, hors liste lui aussi ; cppcheck `funcArgNamesDifferent`
  (`metriques_alerte`) : même nom dans l'en-tête et le code ; cppcheck `uninitvar` (table des
  bases de la cible de fuzz) : mise à zéro. gcc `-fanalyzer` `analyzer-malloc-leak` (`evenements_ban`,
  agrandissement de la table des fins de bannissement, rangé dans `v->bans`) : apparu avec le
  compteur des bannissements placé en tête de la fonction ; faux positif (le bloc est gardé dans
  `v->bans`), mais le compteur est déplacé (à la fin, et dans la sortie du module éteint) et le
  relevé disparaît.
- restants, faux positifs relus : `cert-err33-c` de `config.c` (34 au lieu de 33 : un `fprintf`
  de plus dans le résumé de `--check`, comme les 33 autres) ; `bugprone-sizeof-expression`
  (`test_metriques.c`, `calloc(CASES, sizeof *cases)` d'une table de pointeurs, comme dans
  `bannissement.c` et `quota.c`) ; cppcheck `memleak` (`fuzz_metriques.c` : `return` quand
  `malloc` a rendu `nullptr`, rien à libérer, comme `fuzz_proxy.c` et `fuzz_rtcm.c`) ;
  flawfinder, tampons `char` de taille fixe (en-têtes de réponse de 512 octets dont la longueur
  rendue par `snprintf` est vérifiée, tampon de ligne de 512 octets d'où une ligne trop longue
  fait échouer la page, échappement de 5 octets, noms d'essai), `memcpy` de longueurs vérifiées
  juste avant contre la place restante, `strlen` sur des chaînes terminées, et `printf` /
  `vsnprintf` à format variable (`ecrire`, marquée `[[gnu::format(printf, 2, 3)]]` : chaque
  appel est vérifié par `-Wformat=2`, formats écrits dans le code).

### 3.18 Étape 7 : état des points de montage virtuels (02/12/2026)

Code nouveau : `src/admin/virtuels.c`, `src/ntrip/virtuels.c`, `tests/test_virtuels.c`,
`fuzz/fuzz_virtuels.c` ; `near.c`, `vbs.c`, `connexion.c`, `reponse.c`, `config.c` retouchés. Au
premier passage :

- **corrigés** : scan-build et clang-tidy `NonNullParamChecker` (`virtuels.c`, `memcpy` dans un
  tampon encore vide) : faux positif (le premier ajout alloue toujours, `besoin` ≥ 1 > 0), mais
  la condition d'agrandissement regarde aussi le pointeur nul et le relevé disparaît ;
  `bugprone-implicit-widening-of-multiplication-result` (2, `fuzz_virtuels.c`) : multiplication
  faite en `size_t` ; cppcheck `constVariable` (`test_virtuels.c`) : tableau `const`.
- restants, faux positifs relus : `cert-err33-c` de `config.c` (34 au lieu de 33 : un `fprintf`
  de plus dans le résumé de `--check`, comme les 33 autres) ; cppcheck `memleak`
  (`fuzz_virtuels.c` : `return` quand `malloc` a rendu `nullptr`, rien à libérer, comme
  `fuzz_proxy.c` et `fuzz_rtcm.c`) ; flawfinder, tampons `char` de taille fixe (en-têtes de
  réponse de 512 octets dont la longueur rendue par `snprintf` est vérifiée, heure de 25 octets
  écrite par `snprintf` borné, nombres de 24 et 32 octets, échappement de 6 octets, noms
  d'essai), `memcpy` d'une longueur vérifiée juste avant contre la place du tampon (agrandi par
  `ckd_add` / `ckd_mul`), et `strlen` sur des chaînes terminées.

### 3.19 Réunion des pages de l'administration, PR 38 et 44 (02/12/2026)

Fusion de la page des métriques dans la PR 44 : un seul aiguillage et un seul contrôle d'accès
(`src/ntrip/admin.c`), `src/ntrip/virtuels.c` réduit au relevé, nouvel essai « coût de la page
entière » dans `tests/test_virtuels.c` (`make analyse SEMGREP=0`) :

- listes des deux PR réunies : `cert-err33-c` de `config.c` passe à **35** (un `fprintf` du
  résumé de `--check` pour chaque clé, `metrics` et `virtual_api`, comme les 33 autres) ; les
  lignes en double laissées par la fusion (`adresse.c`, `interne.h`) gardent le compte relevé ;
- **disparus** : les 4 tampons `char` de `src/ntrip/virtuels.c` (en-têtes de réponse et date de
  l'accès et de l'envoi, retirés : l'envoi passe par `admin.c`, qui garde les siens) ;
- **corrigé** : `bugprone-integer-division` (`test_virtuels.c`, position d'essai d'une base :
  rang et colonne calculés à part, en entiers, puis convertis) ;
- restant, faux positif relu : `bugprone-sizeof-expression` (`test_virtuels.c`,
  `calloc(CASES, sizeof *cases)` d'une table de pointeurs de bases, comme `test_metriques.c`,
  `bannissement.c` et `quota.c`).

### 3.20 VBS robuste : défaillance d'essai de la minuterie (03/12/2026)

Relecture de main (08ebe90) : fermeture différée de la connexion VBS, compteur d'octets VBS qui
ne recule plus, refus au plafond compté une fois (`src/ntrip/vbs.c`, `src/ntrip/interne.h` :
aucun relevé nouveau). Nouveau `tests/minuterie.c`, bibliothèque d'essai chargée par la seule
instance « vbs-minuterie » de `tests/service.py`, qui fait échouer à la demande l'armement d'une
minuterie (`event_add`) ; `tests/resolveur.c` gagne un nom d'essai sans relevé de plus
(`make analyse SEMGREP=0`). Relevés de `tests/minuterie.c`, tous relus, faux positifs :

- `getenv` : `CASTER_ESSAI_ECHEC_MINUTERIE_S`, durée en secondes lue par `strtol`, seulement
  comparée ;
- `fopen` : `/proc/self/maps`, chemin fixe, lu pour trouver le vrai `event_add` de libevent dans
  les bibliothèques déjà chargées (à la place de `RTLD_NEXT`, qui demande les extensions GNU) ;
- tampon `char` : une ligne de ce fichier, lue par `fgets` dans sa taille ; une ligne trop longue
  est sautée ;
- `memcpy` (2) : conversions entre pointeur de fonction et pointeur d'objet, de même taille (comme
  `tests/test_auth.c`).

### 3.21 NEAR4 : saturation des mesures MSM4 (03/12/2026)

`src/rtcm/msm.c` (saturation à la place de la troncature) : aucun relevé nouveau. Dans
`tests/test_msm.c`, le nouvel essai de saturation (`convertir_cellules`) déclare trois tampons
de taille fixe `RTCM_TRAME_MAX` de plus (message MSM7 construit, trame MSM7, trame MSM4) :
flawfinder passe de 3 à 6 tampons `char` dans ce fichier (`make analyse SEMGREP=0`). Faux
positifs relus, comme ceux du § 3.14 : le message construit tient toujours dans le tampon (une
trame de 1 satellite et 23 cellules au plus, soit moins de 300 octets), et
`rtcm_msm7_vers_msm4` reçoit la taille du tampon de sortie.

### 3.22 Étape 7 : rotation, effacement et plafond des journaux (04/12/2026)

`src/journal/journal.c` (rotation, rattrapage, effacement par l'âge, plafond de taille),
`src/ntrip/service.c` (minuterie du changement de jour, `jour_local`, `lendemain`),
`src/ntrip/interne.h` (`journal_jour[11]`), `tests/test_journal.c`. Relevés nouveaux, tous des
faux positifs relus (`make analyse SEMGREP=0`) :

- flawfinder `buffer char` (`journal.c` 1 → 5, `service.c` 1 → 10, `interne.h` 10 → 11) : des
  dates « AAAA-MM-JJ » dans des tampons de 11 octets, toujours écrites par `strftime(…, 11, …)`
  dont le retour est vérifié (10), par `memcpy` d'une date déjà validée (`jour_valide`), ou lues
  chiffre à chiffre (`lendemain`, tableau `v[8]` d'entiers) ;
- flawfinder `buffer memcpy` (`journal.c` 1 → 3, `service.c` 4 → 6) : copies de `sizeof` d'un
  tampon de date de 11 octets vers un autre de même taille ;
- flawfinder `buffer strlen` (`journal.c` 6, `service.c` 1) : chemins de journaux et noms de
  fichiers lus par `readdir`, toujours terminés par un octet nul ; la taille des chemins
  construits est calculée avant le `malloc` et passée à `snprintf` ;
- flawfinder `misc fopen` (`tests/test_journal.c` 2) : fichiers d'essai dans le dossier
  temporaire de l'essai (`mkdtemp`).

Deux vrais relevés corrigés avant la PR : un `sscanf` (clang-tidy `cert-err34-c`) remplacé par
une lecture chiffre à chiffre ; un pointeur peut-être nul passé à `strcmp` dans le rattrapage
(scan-build, `clang-analyzer-core.NonNullParamChecker`) écarté par un test explicite ; deux
retours de `snprintf` marqués `(void)` (`cert-err33-c`, tailles calculées juste avant).

### 3.23 Étape 7 : métriques ajoutées (04/12/2026)

`src/admin/metriques.c` : flawfinder `buffer char` passe de 9 à 10 avec la liste fixe `JETS`
(noms des raisons des événements jetés, chaînes littérales) ; faux positif relu, aucun tampon
écrit.

### 3.24 Historique CSV et GELF, PR 62 (04/12/2026)

Nouveaux `src/admin/historique.c`, `src/ntrip/historique.c`, `src/evt/gelf.c`, essais
`tests/test_historique.c` et `tests/test_gelf.c` (`make analyse SEMGREP=0`) :

- **corrigés** : `clang-analyzer-core.uninitialized.Assign` et scan-build « Assigned value is
  garbage » (`historique.c`, champ échappé lu par `strlen` après `journal_echapper`, d'un autre
  fichier, que l'analyseur ne suit pas : tampon mis à zéro) ;
  `clang-analyzer-optin.performance.Padding` (`struct evenements` de `evenements.c` : les deux
  booléens `avec_prise` et `avec_gelf` rangés près de `hmac_pret`) ;
- restants, faux positifs relus :
  - `cert-err33-c` : `snprintf` de textes de taille connue (heure, jour, adresse GELF, chemin
    de dossier ; 8 dans `historique.c`, 1 dans `gelf.c`, 2 et 28 dans les essais) ; `config.c`
    passe de 35 à **39** (les `fprintf` du résumé de `--check` pour `events_gelf`,
    `history_csv` et `history_max_mb`, comme les 35 autres) ;
  - cppcheck `memleak` (`src/ntrip/historique.c`) et `resourceLeak` (`test_historique.c`) : le
    `return` signalé est celui de `if (p == nullptr)`, rien à libérer (comme § 3.1) ;
  - cppcheck `returnImplicitInt` (2, `gelf.c`) : macros `json_array_foreach` et
    `json_object_foreach` de jansson, comme `filtre.c` ;
  - `fonctions`, `essais-seulement historique_purger` : cœur de l'effacement par l'âge, à
    limite donnée, essayé seul ; le binaire passe par `historique_effacer` (garde d'horloge) ;
  - flawfinder : tampons `char` de taille fixe (`HISTORIQUE_*`, `GELF_TAILLE_MAX`, chemins
    `HISTORIQUE_CHEMIN_MAX`) toujours écrits avec leur taille ; `memcpy` de longueurs vérifiées
    juste avant (`ckd_add`, date de 10 octets) ; `strlen` sur des chaînes terminées ; `open`
    (`O_NOFOLLOW`, 0640, chemin de la configuration) ; `fopen` et `umask` des essais (dossier
    temporaire de l'essai) ; `connexion.c` (12) et `config.c` (8) : un `strlen` de plus chacun,
    sur des chaînes terminées (point de montage, `history_csv`) ; `test_config.c` (26) : textes
    YAML des nouveaux essais.

Après la fusion de `main` (PR 60 et 61, 04/12/2026) : `make analyse SEMGREP=0` ne donne rien de
nouveau ni de disparu ; les comptes des §§ 3.22 à 3.24 s'additionnent sans se toucher (fichiers
communs : `service.c`, `interne.h`, `config.c`, lignes de l'un et de l'autre). Dans
`evenements.c`, `jeter_prise` reçoit la raison du jet (§ 3.23) ; aucun relevé n'en change.
### 3.25 Étape 7 : durcissement des journaux, relecture et fuzz (04/12/2026)

`src/journal/journal.c` (journal courant jamais effacé : comparaison par appareil et nœud),
`src/main.c` (descripteurs 0 à 2 rouverts sur `/dev/null`), `tests/test_journal.c`,
`fuzz/fuzz_journal.c` (cible nouvelle). Relevés nouveaux, tous des faux positifs relus
(`make analyse SEMGREP=0`) :

- flawfinder `misc open` (`src/main.c` 1, `tests/test_journal.c` 1, `fuzz/fuzz_journal.c` 1) :
  `/dev/null` (nom fixe) dans `main.c` et l'essai ; un fichier créé avec `O_EXCL` dans le dossier
  `mkdtemp` de la cible ;
- flawfinder `buffer char` (`fuzz/fuzz_journal.c` 9) : noms (`NOM_MAX + 1`), dates (11 octets)
  et chemins (`sizeof dossier + NOM_MAX + 2`) ; chaque copie est bornée avant (`nom_admis`,
  longueur au plus 10 pour une date) et les chemins passent par `snprintf` ;
- flawfinder `buffer memcpy` (`fuzz/fuzz_journal.c` 6) : copies de longueurs vérifiées juste
  avant contre la taille du tampon d'arrivée (au plus `NOM_MAX`, au plus 10, ou la longueur
  d'un caractère UTF-8 déjà lu dans la sortie) ;
- flawfinder `buffer strlen` (`fuzz/fuzz_journal.c` 5) : noms rendus par `readdir` ou tampons
  terminés par la cible elle-même.
- flawfinder `buffer char` (`src/ntrip/service.c` 10 → 11) : `char **garder[2][2]` du
  rechargement (chemins `log` et `access_log` gardés tels qu'au démarrage) : un tableau de
  pointeurs, aucun tampon de caractères.

Deux relevés de la cible corrigés avant la PR : un retour de `symlink` ignoré (gcc
`-Wunused-result`) et des tableaux de lignes lus par l'analyseur de gcc comme peut-être non
initialisés (initialisés à zéro).

### 3.26 Étape 10 : générateur de charge NTRIP (04/12/2026)

`tests/charge_ntrip.c`, `tests/charge_outils.c`, `tests/test_charge.c` (outil de banc, hors du
caster : `docs/banc-charge.md`). Au premier passage :

- **corrigés** : `snprintf` à format non constant (flawfinder niveau 4, chemins de `/proc`) :
  formats constants ; `clang-analyzer-core.BitwiseShift` (décalage de l'histogramme que
  l'analyseur croyait négatif) : calcul réécrit sans soustraction ; `clang-analyzer-core.NullDereference`,
  cppcheck `memleak` et `bugprone-sizeof-expression` (flux du caster VBS simulé alloués un par
  un, rangés dans un tableau de pointeurs) : tableau de structures alloué une fois ;
  `bugprone-narrowing-conversions` (base64 par opérateur conditionnel, de type `int`) : deux
  `if` ; `bugprone-misplaced-widening-cast` ; `cert-err33-c` (13, `printf` et `fprintf` du
  résumé et des messages d'erreur) : `(void)` ; `bugprone-not-null-terminated-result` (`memcpy`
  de 3 octets d'essai) : octets écrits un à un.
- relecture de la PR 68 (réponse NTRIP 1 sans ligne vide, chunked côté rover, recalage après
  un CRC faux, retards, flux VBS) : `bugprone-integer-division` (rang du rover dans sa base,
  division entière voulue) : écrite dans une variable entière ; `optin.performance.Padding`
  (tableau des cas d'en-tête de `test_charge.c`) : champs réordonnés.
- restants, faux positifs relus : flawfinder `buffer char` (`charge_ntrip.c` 12,
  `charge_outils.c` 7, `test_charge.c` 1) : tampons de taille fixe toujours remplis par
  `snprintf` dont le retour est vérifié quand il compte (GGA, base64, chemins), adresses
  binaires de `inet_pton` (16 octets), ou chemin VBS copié borné à sa taille moins un ;
  `buffer memcpy` (`charge_outils.c` 2) : données d'un morceau chunked, au plus la place restante
  de la sortie (aussi grande que l'entrée), et chemin VBS borné ; `buffer strlen`
  (`charge_ntrip.c` 1, `charge_outils.c` 2, `test_charge.c` 3) : motifs et noms constants ou
  phrases GGA terminées ; `misc open` et
  `buffer read` (`charge_ntrip.c`, 1 chacun) : fichiers de `/proc`, lecture bornée à la taille
  du tampon moins un ; `misc fopen` (`charge_ntrip.c` 2) : fichier CSV et fichiers de
  configuration écrits dans le dossier donné par l'opérateur.
### 3.27 Étape 9 : relais amont (04/12/2026)

Fichiers nouveaux `src/amont/amont.c`, `src/amont/amont.h`, `src/ntrip/amont.c`,
`tests/test_amont.c`, `fuzz/fuzz_amont.c` ; retouches de `src/config/config.c` (clé `relay`),
`src/ntrip/interne.h`, `src/ntrip/evenements.c` (`relais.refus`), `src/admin/metriques.c`
(`caster_relay_refusals_total`), `tests/test_config.c`. Relevés de `make analyse SEMGREP=0`.

Corrigés avant la PR (vrais relevés, sans défaut de comportement) : deux branches identiques
réunies dans la lecture de la réponse (`bugprone-branch-clone`) ; un `fprintf` du résumé marqué
`(void)` comme ses voisins (`cert-err33-c`, `config.c` de nouveau à 35) ; deux `struct service *`
passés en `const` (cppcheck `constVariablePointer`) ; un `sscanf("%2X")` de `tests/test_amont.c`
remplacé par `strtoul` avec contrôle de la fin (`cert-err34-c`).

Faux positifs relus, ajoutés à `outils/analyse-attendu.txt` :

- clang-tidy `bugprone-not-null-terminated-result` (`amont.c` 1) : `memcpy(…, "\r\n", 2)` à
  la fin de l'en-tête `Authorization` de la requête, qui n'est pas une chaîne terminée à cet
  endroit : la suite de la requête est écrite après, et la longueur rendue fait foi
  (`fuzz_amont` vérifie `strlen(requête) == longueur`) ; (`tests/test_amont.c` 1) :
  `memcpy(lettres, "ICY 200 OK\r\n", 12)` en tête d'un tampon terminé à part.
- clang-tidy `bugprone-sizeof-expression` (`src/ntrip/amont.c` 1) : `calloc(n, sizeof *t)` avec
  `t` de type `struct relais **` : un tableau de pointeurs, la taille voulue est bien celle d'un
  pointeur (même relevé que `diffusion.c`, `sessions.c`).
- cppcheck `memleak` (`src/ntrip/amont.c` 1) : la connexion allouée dans `ouvrir` est aussitôt
  chaînée dans `s->connexions` (et notée dans `r->cnx`) ; elle est libérée par
  `connexion_fermer`, y compris quand l'essai échoue sur-le-champ. cppcheck ne suit pas la
  liste (ASan et valgrind propres sur `tests/amont.py`).
- flawfinder `misc open` (`amont.c` 1) : ouverture du fichier d'identifiants avec
  `O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK`, puis `fstat` sur le descripteur (fichier ordinaire, au
  propriétaire, mode 0600 ou 0400) : pas de course entre contrôle et usage ; (`tests/test_amont.c`
  1) : fichier d'essai créé `O_EXCL` dans un dossier `mkdtemp`.
- flawfinder `buffer read` (`amont.c` 1) : lecture bornée à `sizeof t - total` (1 025 octets au
  plus, un de plus que le plafond pour voir un fichier trop gros) ; (`src/ntrip/amont.c` 1) : un
  octet lu du tube de fin de résolution, dans une variable d'un octet.
- flawfinder `format snprintf` (`amont.c` 1) : format littéral (`AMONT_ENTETE_JETON ": %s\r\n"`),
  retour vérifié contre la place restante ; (`tests/test_config.c` 1 → 2) : format littéral
  (macro `ECOUTE`), place calculée pour 300 relais.
- flawfinder `buffer char` : tampons de taille fixe, toujours écrits bornés : `amont.c` 5
  (fichier d'identifiants, paire « utilisateur:mot de passe » effacée après usage, requête),
  `amont.h` 1 (`ligne[AMONT_LIGNE_MAX]`, écrite avec contrôle de `n`), `src/ntrip/amont.c` 8
  (requête, hôte, GGA, début du flux ICY de 64 octets), `interne.h` 11 → 12 (jeton
  `jeton_relais[33]`, écrit en hexadécimal par `RAND_bytes`), `config.c` 10 → 13, `evenements.c`
  29 → 30, `metriques.c` 10 → 11 (liste fixe `REFUS_AMONT`), `tests/test_amont.c` 11,
  `fuzz/fuzz_amont.c` 2.
- flawfinder `buffer memcpy` : copies de longueurs mesurées avant, vers des tampons dont la
  place est vérifiée : `amont.c` 6, `src/ntrip/amont.c` 3, `tests/test_amont.c` 4.
- flawfinder `buffer strlen` : chaînes terminées (champs de `caster.yaml` lus et validés,
  littéraux) : `amont.c` 8, `config.c` 7 → 8, `tests/test_amont.c` 12, `tests/test_config.c`
  20 → 23, `fuzz/fuzz_amont.c` 3.

Réunion dans le train 1 (PR 62, 70, 67, 68, 69, 71 ; 04/12/2026) : les comptes des §§ 3.24 et
3.27 s'additionnent sur les fichiers communs. `src/config/config.c` : `buffer char` 10 → 13,
`buffer strlen` 7 → 9 (un de la PR 62, un de celle-ci) ; `tests/test_config.c` `buffer strlen`
20 → 29 (6 + 3) ; `src/ntrip/evenements.c` `buffer char` 29 → 30. `make analyse SEMGREP=0` ne
donne ensuite rien de nouveau ni de disparu.
### 3.28 Reprise de l'ancien caster : `caster-reprise` (04/12/2026)

`src/reprise/` (`caster_reprise.c`, `rapport.c`, `ancien.c`, `plan.c`), `tests/test_reprise.c`,
`fuzz/fuzz_reprise.c`. Relevés nouveaux relus un à un (`make analyse SEMGREP=0`) :

- clang-tidy `cert-err33-c` (`caster_reprise.c` 29, `ancien.c` 12, `plan.c` 7, `rapport.c` 4,
  essai et fuzz 1 chacun) : retours de `snprintf` vers des tampons de taille fixe (texte
  tronqué au pire, jamais lu au-delà), de `fprintf`/`fputs` vers un flux `open_memstream` dont
  `fclose` est vérifié, ou de `fprintf(stderr, …)` ;
- clang-tidy `bugprone-sizeof-expression` (`ancien.c` 6) : `malloc(n * sizeof *t)` et `qsort(t,
  n, sizeof *t, …)` où `t` est un tableau de pointeurs : c'est bien la taille d'un pointeur qui est
  voulue (même forme que `bannissement.c`, `quota.c`) ;
- clang-tidy `misc-no-recursion` (`plan.c` 4) : parcours de l'arbre de `caster.yaml` ; sa
  profondeur est bornée par la lecture YAML (`yaml.c`, même relevé) ;
- clang-tidy `clang-analyzer-optin.performance.Padding` (`plan.c`) : `struct cle`, tables
  constantes d'une soixantaine d'entrées ; 8 octets de bourrage par entrée, sans conséquence ;
- clang-tidy `clang-analyzer-unix.Malloc` (`caster_reprise.c`) : la copie de chemin (`strdup`)
  est rangée dans `r->fichiers[]`, libérée à la fin ; l'analyseur perd la trace par le tableau ;
- cppcheck `memleak` (`ancien.c`, `rapport.c`) : `n_toutes` est libéré sur tous les chemins
  (dernier `free` en fin de fonction) ; `nv` (résultat de `realloc`) est rangé dans
  `r->elements` ;
- flawfinder `buffer char`, `buffer memcpy`, `buffer strlen`, `format printf/snprintf/
  vsnprintf/vfprintf`, `misc open` : tampons de taille fixe écrits par `snprintf` (taille
  passée), copies dont la longueur est calculée avant l'allocation (débordement vérifié par
  `ckd_add`/`ckd_mul`), chaînes toujours terminées, formats constants (attribut
  `format(printf)` vérifié par le compilateur), `open` avec `O_EXCL | O_NOFOLLOW | O_CLOEXEC`.
- flawfinder `buffer getenv` (`caster_reprise.c` 1) : `CASTER_REPRISE_ESSAI`, lu seulement
  dans les binaires d'essai (`#ifdef CASTER_ESSAIS`, absent du binaire durci) et comparé à deux
  mots fixes par `strcmp` (arrêt brutal ou échec simulés avant le renommage final).

Corrigés avant la PR : un `realpath` (hors de la base POSIX visible ici, refusé par clang)
remplacé par `fchdir` + `getcwd` ; deux pointeurs peut-être nuls passés à `memcpy`
(`clang-analyzer-core.NonNullParamChecker`, tampons de texte de `ancien.c` et `plan.c`) écartés
par un test explicite ; un résultat d'essai déréférencé sans test (gcc `-fanalyzer`) ; des
multiplications en `int` élargies (`bugprone-implicit-widening-of-multiplication-result`) ; un
`memcpy` sans octet nul visible (`bugprone-not-null-terminated-result`) ; une variable de portée
trop large et un membre inutilisé (cppcheck).
### 3.29 Étape 7 : API d'administration JSON (04/12/2026)

Code nouveau : `src/admin/api.c`, `src/admin/api.h`, `src/ntrip/api.c`, `tests/test_api.c`,
`fuzz/fuzz_api.c` ; `auth.c`, `config.c`, `connexion.c`, `reponse.c` retouchés
(`make analyse SEMGREP=0`). Au premier passage :

- **corrigés** : scan-build et clang-tidy `NonNullParamChecker` (`api.c`, `memcpy` dans un tampon
  encore vide : même faux positif et même correction qu'au § 3.18, la condition d'agrandissement
  regarde aussi le pointeur nul) ; `bugprone-assignment-in-if-condition` (`src/ntrip/api.c`,
  allocation du corps d'un `POST` sortie de la condition, taille bornée à 4096 octets avant) ;
  cppcheck `constVariable` (`api.c`, tableau `const`).
- restants, faux positifs relus : `cert-err33-c` de `config.c` (37 au lieu de 35 : deux `fprintf`
  du résumé de `--check`, `admin_header_auth` et `admin_url_credentials`, comme les autres) ;
  cppcheck `memleak` : `src/ntrip/api.c` (`servir_texte` confie le corps à `servir`, qui le
  passe à l'evbuffer ou le libère), `fuzz_api.c` et `test_api.c` (2) (`return` quand `malloc` a
  rendu `nullptr`, rien à libérer, comme `fuzz_virtuels.c`) ; clang-tidy
  `bugprone-not-null-terminated-result` (`test_api.c` : préfixe « id= » copié sans son nul dans un
  texte terminé trois lignes plus bas) ; flawfinder : tampons `char` de taille fixe (en-têtes de
  réponse de 512 octets dont la longueur rendue par `snprintf` est vérifiée, date, nombres de 24,
  32 et 40 octets écrits par `snprintf` borné, heure UTC d'une GGA coupée à `API_UTC_MAX - 1`,
  adresses IP de `API_IP_MAX` écrites par `inet_ntop` borné, nom de machine de 256 octets fini
  par un nul, liste de types de `API_TYPES_MAX` × 6 octets), `memcpy` d'une longueur vérifiée
  juste avant (tampon agrandi par `ckd_add` / `ckd_mul`, champs d'une GGA bornés à la taille du
  tampon), et `strlen` sur des chaînes terminées (dont 2 dans `auth.c` : nom d'utilisateur reçu,
  comparé ensuite en temps constant).

Réunion dans le train 2 (04/12/2026) : `src/config/config.c` `cert-err33-c` 39 → 41. Main en
comptait 39 après le train 1 (35, plus 4 `fprintf` du résumé de `--check` de la PR 62, § 3.24) ;
les 2 d'ici s'y ajoutent. Compte final : 41.

### 3.30 ClickHouse : écriture des événements (04/12/2026)

Étape 7, `docs/extensions/clickhouse.md`. Nouveaux `src/stats/lot.c`, `src/stats/lot.h`,
`src/stats/clickhouse.c`, `tests/test_clickhouse.c`, `fuzz/fuzz_clickhouse.c` ; les relevés
clang-tidy et cppcheck de la première passe ont été corrigés dans le code (`(void)` sur
`snprintf` et `fprintf`, conversions explicites, `strtol` à la place de `atoi`, tableau
initialisé). Restent des relevés flawfinder génériques, tous relus, faux positifs
(`make analyse SEMGREP=0`) :

- tampons `char` de taille fixe : hôte, chemin, base, table, utilisateur, mot de passe, en-tête
  `Host`, extraits de réponse ; chaque écriture reçoit la taille du tampon et la longueur est
  vérifiée avant (`ch_url_lire`, `ch_nom_valide`, `ch_mot_de_passe_lire`) ;
- `strlen` sur des chaînes déjà validées et terminées ; `memcpy` de longueurs bornées juste
  avant (avec `ckd_add` pour la taille d'un lot) ;
- `snprintf` à format non littéral (`src/stats/lot.c`, 2) : `MODELE_CREER` et `MODELE_PARTS` sont
  des macros littérales (flawfinder ne les déplie pas) ; base et table sont des noms
  `[A-Za-z_][A-Za-z0-9_]*` déjà validés ;
- relecture de la PR 63 (jeton de déduplication, essais bornés, délai total, contrôle de taille) :
  tampons de plus pour le jeton (64 octets), les noms de base et de table, le texte du `DROP
  PARTITION` (borné par `SQL_JETER_MAX`) et les identifiants de partition (64 octets, longueur
  vérifiée avant le `memcpy`) ; `strlen` sur ces mêmes chaînes terminées ;
- `src/ntrip/service.c` (+1 tampon) : la table des clés `clickhouse_*` gardées au rechargement ;
  `src/ntrip/evenements.c` (+1) : mot de passe lu, effacé par `OPENSSL_cleanse` après usage ;
  `tests/test_config.c` (+2 `strlen`) : textes de configuration de l'essai ClickHouse.

#### 3.30.1 Durée de vie et plafond de taille réglables (04/12/2026)

Décision du propriétaire du 04/12/2026 (« 6 mois pour tous, avec expulsion auto si le poids est
trop important, à paramétrer dans le back-office ») : `clickhouse_ttl_days` de 0 à 36 500 (0 :
pas de ligne `TTL`), `clickhouse_max_mb` jusqu'à 1 048 576, les deux appliqués au rechargement ;
durée de vie de la table relue (`system.tables`) et corrigée (`ALTER TABLE … MODIFY TTL` ou
`REMOVE TTL`). Relevés flawfinder de plus, relus, faux positifs (`SEMGREP=0 make analyse`) :

- `src/stats/lot.c` (+2 `snprintf` à format non littéral) : `EXPRESSION_TTL`, macro littérale
  (« `toDateTime(heure) + INTERVAL %lld DAY DELETE` ») collée à d'autres littéraux, dans
  `ch_sql_creer` et `ch_sql_ttl` ; flawfinder ne déplie pas les macros. Arguments : noms validés
  par `ch_nom_valide`, nombre de jours borné (0 à 36 500) ; (+1 tampon) : ligne `TTL` du `CREATE
  TABLE`, taille fixée par `sizeof` du format plus 24 octets pour le nombre, longueur vérifiée ;
- `src/stats/clickhouse.c` (+1 tampon) : texte de l'`ALTER TABLE … TTL`, borné par `SQL_TTL_MAX`
  et vérifié par `ch_sql_ttl` ; (+2 `strlen`) : textes SQL rendus terminés par `ch_sql_creer` et
  `ch_sql_ttl_lire` ;
- `tests/test_clickhouse.c` (+1 tampon, +2 `strlen`) : texte de l'`ALTER` essayé, réponses
  d'essai littérales ; `tests/test_config.c` (+1 `strlen`) : textes des bornes admises.

- relecture de la PR 63 (DROP en vol après un changement de plafond) : `src/stats/clickhouse.c`
  (+1 tampon, +1 `memcpy`) : `jeter_envoye`, identifiant de la partition du `DROP` en vol, de la
  même taille que `struct ch_partition.id` (`CH_PARTITION_MAX + 1`), copié depuis un choix dont
  l'identifiant a été vérifié et terminé à la lecture (`id_valide`) ; le WARNING d'un `DROP`
  refusé le nomme, au lieu de lire `a_jeter[a_jeter_k]` (case périmée, ou hors du tableau quand
  64 choix avaient été abandonnés). Placé après `instance` pour ne pas créer de bourrage
  (clang-analyzer `optin.performance.Padding`).

`outils/analyse-attendu.txt` : neuf comptes changés en place, lignes non retriées.

Réunion dans le train 2 (04/12/2026) : les comptes de ce paragraphe et ceux des §§ 3.22 à 3.29
s'additionnent sur les fichiers communs : `src/ntrip/service.c` `buffer char` 1 → 12 (10 du
train 1, 1 d'ici), `tests/test_config.c` `buffer strlen` 20 → 32 (9 + 3),
`src/ntrip/evenements.c` `buffer char` 29 → 31 (1 + 1).

### 3.31 Étape 7 : schéma des réglages (04/12/2026)

`src/config/schema.c` (écriture du schéma par jansson), `src/config/config.c` (description des
clés tirée des tables de lecture : `config_decrire_cle`), `tests/test_schema.c`. Relevés
nouveaux, tous des faux positifs relus (`make analyse SEMGREP=0`) :

- flawfinder `buffer char` (`config.c` 10 → 11, `schema.c` 2, `tests/test_schema.c` 16) :
  noms « section.clé » de 128 octets écrits par `snprintf` (tronqués au pire, jamais débordés ;
  les noms de clés sont des littéraux du code, 40 caractères au plus), et, dans l'essai, valeurs
  YAML d'essai écrites par `snprintf` ou `memset` dans la limite de leur taille, tables fixes de
  lettres pour inverser la casse, cellules du contrat lues ligne à ligne (noms copiés par
  `snprintf` avec leur taille) ;
- flawfinder `buffer memcpy` (`config.c` 2 → 9) : lecture des défauts dans un élément de
  section, `memcpy(&x, place, sizeof x)` vers une variable du type exact du champ (entier,
  `uint16_t`, réel, booléen, niveau, conversion, pointeur) ; `place` vient de `offsetof` sur le
  type de structure où la fonction de défauts a écrit ;
- flawfinder `buffer strlen` (`tests/test_schema.c` 4) : textes terminés par un octet nul
  (aides du schéma, chemin d'une clé, valeurs permises bornées à 63 octets avant copie) ;
- cppcheck `unusedStructMember` (`config.c`, union `element_defauts`) : l'union ne sert qu'à
  réserver la place et l'alignement du plus grand élément de section ; ses membres ne sont pas
  lus par leur nom, c'est voulu (même cas que `entete_bloc` dans `filtre.c`) ;
- clang-tidy `misc-no-recursion` (`tests/test_schema.c` 2) : construction des documents
  d'essai, récursive sur l'imbrication des sections du schéma (3 niveaux au plus :
  `rtcm_filter.convert`), essai seulement.

Trois vrais relevés corrigés avant la PR : une conversion de pointeur à travers `void *`
(clang-tidy `bugprone-casting-through-void`) remplacée par une affectation depuis `void *` ; une
configuration lue sans initialisation dans un chemin d'échec de l'essai
(`clang-analyzer-core.UndefinedBinaryOperatorResult`) ; un membre d'union nommé `syslog`, que
flawfinder prenait pour un appel à `syslog()`, renommé. Retours de `fprintf` marqués `(void)`
(`cert-err33-c`).

Réunion dans le train 2 (04/12/2026) : `src/config/config.c` `buffer char` 10 → 14 (3 du
§ 3.27, 1 d'ici) ; `buffer memcpy` 2 → 9, d'ici seulement.

### 3.32 Étape 9 : TLS des écoutes (04/12/2026)

`src/net/tls.c` (contexte TLS d'une écoute), `src/config/fichiers.c` (`fichiers_tls`),
`src/ntrip/connexion.c` (bufferevent OpenSSL, poignée de main ratée), `src/ntrip/service.c`
(rechargement du certificat), `tests/test_tls.c`. `make analyse SEMGREP=0` :

- **corrigés** avant la PR : `cert-err33-c` (5 dans `tls.c`, 2 dans `connexion.c`, 6 dans
  l'essai) : `snprintf` et `fprintf` de textes de journal ou d'essai, tronqués au besoin ou de
  taille connue, marqués `(void)` ; `constVariablePointer` (cppcheck, essai) : pointeur rendu
  `const` ; `getenv("TMPDIR")` de l'essai retiré (dossier sous `/tmp`, comme les autres essais).
- restants, faux positifs relus : flawfinder `buffer char` (`tls.c` 4 : raisons d'OpenSSL et copie
  d'un texte d'erreur, tampons de 128 octets et `ERREUR_TEXTE_MAX`, remplis par `snprintf` bornés ;
  `connexion.c` 19 → 20 : raison de la poignée ratée, même borne ; essai : chemins de 128 octets
  remplis par `snprintf`) ; essai : `memcpy` (le début d'une chaîne PEM, plus court que le texte
  lu, dans un tampon plus grand de 64 octets), `strlen` sur des chaînes terminées, `fopen` de
  fichiers du dossier temporaire de l'essai (`mkdtemp`).
- relecture de la PR 72 : `cert-err33-c` de `fichiers.c` passe de 7 à 8 (`fprintf` de
  l'avertissement « clé privée lisible par le groupe ou les autres », même forme que les autres
  avertissements de `fichiers_avertissements`, sortie d'erreur) ; essai : `buffer char` 14 → 19
  (chemins et tampon de lecture de 16 octets des essais de suites, de renégociation et de droits,
  remplis par des appels bornés), `race chmod` 2 (droits de la clé changés puis relus dans le
  dossier temporaire de l'essai, que seul l'essai écrit).

### 3.33 Suites de la relecture du train 2 (05/12/2026)

`tests/test_schema.c` : flawfinder `buffer strlen` 4 → 6. Les deux de plus sont dans l'essai
qui vérifie qu'une règle de `x-regles` est attachée à chaque clé que son texte nomme
(`mot_present`, `essai_regles_attachees`) : `strlen` d'un nom de propriété et d'un texte de
règle lus dans le schéma par jansson, chaînes toujours terminées par un nul. Faux positifs.
`make analyse SEMGREP=0` ne donne ensuite rien de nouveau ni de disparu.

### 3.34 Étape 7 : API d'administration en Protobuf (04/12/2026)

Code nouveau : `src/api/etat.c`, `src/api/pb.c`, `src/ntrip/api_pb.c`, `tests/test_api_pb.c`,
`fuzz/fuzz_api_pb.c` ; code généré `src/api/genere/` (protobuf-c 1.4.1, `THIRD_PARTY.md`).

- **Réglage** : `outils/analyse.sh` passe `-isystem src/api/genere` aux compilateurs (comme
  `make`) ; le code généré est laissé hors de cppcheck (`-i`) et de semgrep, comme une
  bibliothèque, mais scan-build le lit avec le binaire (compté dans les fichiers attendus).
- **corrigés au premier passage** : `bugprone-suspicious-memory-comparison` (`fuzz_api_pb.c` :
  `memcmp` d'une structure à remplissage, comparée maintenant champ par champ) ;
  `bugprone-assignment-in-if-condition` (`etat.c` : tampon alloué avant les contrôles) ;
  `bugprone-implicit-widening-of-multiplication-result` (`test_api_pb.c`) ; `cert-err33-c` (2
  `fprintf` de `api_pb.c`, 1 de `config.c`, 7 `snprintf` de `test_api_pb.c` aux tailles fixes) :
  `(void)` écrit.
- restants, faux positifs relus : cppcheck `missingInclude` (3) : l'en-tête généré est trouvé
  par `-isystem`, que cppcheck ne reçoit pas (le donner lui ferait lire le `#error` de version de
  l'en-tête sans l'en-tête système) ; flawfinder : tampons `char` de taille fixe (nom de point de
  montage de 101 octets, copie du journal, empreintes `EVT_HEX + 1` de `evenements.c`), `memcpy`
  de longueurs vérifiées juste avant (`api_nom_valide`, `strnlen` bornée), `strlen` sur des
  chaînes terminées (`connexion.c`, nom du compte d'une source en quarantaine), `read` borné à
  `API_FICHIER_MAX + 1` octets, `open` du fichier d'état en `O_NOFOLLOW`, de son temporaire en
  `O_EXCL` et de son dossier ; dans `test_api_pb.c`, `access` et `chmod` sur un dossier d'essai
  privé (`mkdtemp`).
- relecture de la PR 64 (fichiers renommés `api_pb.c`, `test_api_pb.c`, `fuzz_api_pb.c`) : un
  tampon `char` de plus dans `etat.c` (dossier du fichier d'état absent, 4 096 octets, écrit par
  `snprintf` borné) : faux positif ; aucun autre relevé.

### 3.35 Fusion de `main` dans la PR 64 (API Protobuf, 05/12/2026)

`main` (PR 65 à 76 : API JSON, TLS, relais amont, ClickHouse, schéma des réglages…) fusionnée dans
`travail/api-protobuf`. `outils/analyse-attendu.txt` modifié **en place**, sans re-tri : les
lignes de `main` d'abord, celles de la PR 64 (§ 3.34) gardées à la fin, comme avant.

- Deux comptes sont la **somme** des deux côtés, chacun ayant ajouté un relevé au même fichier
  depuis l'ancêtre commun (11 et 29) : `src/ntrip/connexion.c` `1 buffer strlen` 12 → 13 (la PR
  64 : nom du compte d'une source en quarantaine, § 3.34 ; `main` : un ajout déjà relu de son côté) et
  `src/ntrip/evenements.c` `2 buffer char` 31 → 33 (+2 de chaque côté : empreintes `EVT_HEX + 1`
  de `admin.action`, § 3.34 ; et les deux ajoutés par `main`, déjà relus dans ses paragraphes).
  Mêmes faux positifs qu'écrits dans ces paragraphes : chaînes terminées, tampons de taille fixe.
- `src/ntrip/evenements.c` `1 buffer strlen` : 6 (la valeur de la PR 64 ; `main` n'en ajoutait pas).
- Le code de la fusion (`admin_controler` dans `api.c` à la place du contrôle d'`admin.c`, quarantaine
  vérifiée par `amont.c`, `origine_pb` de `pb.c`, masque des clés vues de `config.c` en tableau,
  lignes du schéma des réglages, essais ajoutés à `tests/test_metriques.c`, `tests/test_schema.c`,
  `tests/admin_pb.py`) n'apporte **aucun relevé nouveau** : `make analyse SEMGREP=0` ne montre ni
  relevé nouveau ni disparu après ces deux changements de compte.

### 3.36 Borne de la purge (05/12/2026)

Purge des journaux et de l'historique corrigée (aucune ligne au-delà de la durée réglée :
`docs/contrats/journaux.md` § 6.1). Le code du caster n'apporte aucun relevé nouveau. Un seul
compte change, dans un essai :

- flawfinder `2 buffer char` (`tests/test_historique.c` 30 → 33) : les trois tampons de taille
  fixe de `jours_gardes` (essai « borne » : chemin `p[512]`, jour `j[HISTORIQUE_JOUR_TAILLE]`, nom
  `nom[64]`). Faux positifs, comme les trente autres du fichier : remplis par `snprintf` borné,
  `historique_jour` et `historique_nom_jour`, qui reçoivent la taille et terminent la chaîne ; le
  retour de `snprintf` et celui de `historique_nom_jour` sont vérifiés.

`make analyse SEMGREP=0` ne montre ni relevé nouveau ni disparu après ce changement de compte.

### 3.37 Schéma : onglets et valeurs conseillées (05/12/2026)

`caster --schema` range chaque clé dans un onglet et un sous-onglet et donne des valeurs
conseillées (`src/config/schema.c`, `tests/test_schema.c`). Aucun relevé nouveau des compilateurs,
de clang-tidy ni de cppcheck (trois relevés cppcheck du premier passage, dus aux macros
`json_array_foreach` que cppcheck ne connaît pas, ont disparu en écrivant ces boucles avec
`json_array_size` et `json_array_get`). Trois comptes flawfinder changent, en place :

- `2 buffer char` (`schema.c` 2 → 3 : préfixe de section de `NOM_MAX` octets, écrit par `snprintf`
  borné ; `tests/test_schema.c` 16 → 21 : noms de section et noms complets de clés, de 128
  ou 192 octets, écrits par `snprintf` borné ou par `nom_complet`, qui reçoit la taille) ;
- `1 buffer strlen` (`tests/test_schema.c` 6 → 9 : titres, descriptions et raisons lus dans le
  JSON par `json_string_value`, donc terminés, et contrôlés non nuls avant).

`make analyse SEMGREP=0` ne montre ni relevé nouveau ni disparu après ces changements de compte.

### 3.38 Étape 8 : modules WebAssembly (05/12/2026)

Code nouveau : `src/wasm/moteur.c` (adaptateur du moteur WAMR 2.4.6), `src/ntrip/wasm.c` (service :
chargement, appels, erreurs), `tests/test_wasm.c`, `tests/wasm/*.c` (modules d'essai, compilés
pour wasm32 : ni dans le binaire ni dans les essais natifs, lus par cppcheck seulement),
`fuzz/fuzz_wasm_charger.c`, `fuzz/fuzz_wasm_appel.c`. `outils/analyse-attendu.txt` modifié
**en place**, sans re-tri : quatre comptes changés, lignes nouvelles à la fin.

- **Réglage** : `outils/analyse.sh` passe `-isystem build/tiers/sources/wamr-src/core/iwasm/include`
  aux compilateurs (comme `make`, `WAMR_INC`) ; `moteur.c` inclut `<wasm_export.h>` en en-tête
  système (cppcheck ne le cherche pas : `missingIncludeSystem` déjà écarté). `outils/wamr.sh`
  ajouté aux scripts lus par shellcheck (aucun relevé). La bibliothèque WAMR elle-même n'est pas
  analysée (code tiers, `THIRD_PARTY.md`), comme `nats.c`.
- **corrigés au premier passage** : gcc `-fanalyzer` `analyzer-malloc-leak` et
  `analyzer-possible-null-dereference` (`wasm.c`, tableau des filtres alloué sous condition :
  allocation et contrôle réunis), avec en plus un vrai défaut trouvé en relisant : un nom de base
  `apply` dont la copie avait manqué (mémoire) était ensuite comparé par `strcmp` (contrôlé
  maintenant) ; `analyzer-use-of-uninitialized-value` (`test_wasm.c` : `struct erreur` mise à
  zéro) ; clang-tidy `misc-no-recursion` (2, `appeler` et `instancier` : l'appel ne refait plus
  l'instance lui-même, `prete()` la refait avant l'appel suivant) ;
  `bugprone-assignment-in-if-condition` (`moteur.c`) ; `bugprone-not-null-terminated-result` et
  `bugprone-implicit-widening-of-multiplication-result` (`wasm.c`) ; `cert-err33-c` (`snprintf`,
  `fprintf`, `fclose` de `wasm.c`, `moteur.c`, `config.c`, `test_wasm.c`, `fuzz_wasm_appel.c` :
  `(void)` écrit) ; cppcheck `funcArgNamesDifferent` (`evenements_wasm`) ; ruff `F401`
  (`tests/wasm.py`). Une fonction employée par les essais seulement (`wasm_crochet_de`) retirée.
- restants, faux positifs relus : cppcheck `memleak` (`wasm.c`, `nouveaux` au `return` qui suit
  justement son allocation ratée : le pointeur y est nul) ; cppcheck `variableScope`
  (`diffusion.c`, `tampon` : la trame filtrée y est écrite dans le bloc, puis lue par `p` après
  lui ; le réduire au bloc la rendrait invalide) ; cppcheck `unusedStructMember` 1 → 2
  (`config.c`, membre `wasm_filtre` de l'union des défauts, même cas que `journal_systeme`) ;
  flawfinder : tampons `char` de taille fixe (empreinte hexadécimale de 65 octets, texte
  d'exception du moteur de 128, ligne de journal, adresse IP `INET6_ADDRSTRLEN`, tableaux de noms
  de `metriques.c` 11 → 14, paramètre `tampon[RTCM_TRAME_MAX]` d'`interne.h` 12 → 13 et sa
  variable de `diffusion.c` 1 → 2) ; `memcpy` dont la longueur est contrôlée juste avant (compte,
  point de montage et adresse : somme comparée à `WASM_TAMPON` ; trame : `RTCM_TRAME_MAX` ;
  réponse du filtre : longueur rendue bornée avant la copie ; copie du module de taille `n`
  allouée juste avant) ; `strlen` sur des chaînes terminées (configuration, adresse écrite par
  `inet_ntop`) ; dans les essais et le fuzz, `getenv` (`CASTER_WASM_DOSSIER`, dossier des
  modules d'essai), `fopen` du module d'essai, chemin de 512 octets écrit par `snprintf` borné.

**Correctifs de la relecture de la PR 78 (05/12/2026)** : liste fermée d'exports, réservoir borné,
trame de position gardée pour les rovers NEAR, module mis de côté. Ces commits avaient été poussés
sans refaire `make analyse` (job `analyse` de la CI rouge) ; relevés relus un par un :

- **corrigé** : clang-tidy `bugprone-narrowing-conversions` (`moteur.c`, nom d'export recopié dans
  le message de refus : le caractère est choisi par un `if`, sans passer par un `int`) ; cppcheck
  `unusedStructMember` (`moteur.c`, membre d'union qui ne servait qu'à aligner l'en-tête du
  réservoir : remplacé par `alignas(max_align_t)`).
- **faux positifs, comptes changés en place** : flawfinder `2 buffer memcpy` (`moteur.c` 6 → 9 :
  les trois pointeurs de fonction du réservoir copiés dans la structure de WAMR, taille
  `sizeof(void *)` vérifiée par `static_assert` ; `diffusion.c` 1 → 3 : `trame_rovers`, longueur
  comparée à `sizeof b->trame_rovers` ou à `sizeof b->trame_position` juste avant) ; `2 buffer char`
  (`interne.h` 13 → 14 : `trame_rovers[NEAR_TRAME_POSITION_MAX]` ; `moteur.c` 3 → 4 : texte de 48
  octets du nom d'export refusé, rempli par une boucle bornée ; `wasm.c` 7 → 8 : nom de base
  échappé par `journal_echapper`, qui reçoit la taille) ; `1 buffer strlen` (`wasm.c` 6 → 7 : point
  de montage terminé, venu de la configuration ; `moteur.c`, ligne nouvelle : noms constants de la
  liste d'exports).
- **ligne nouvelle** : `fonctions essais-seulement wasm_moteur_memoire` (`moteur.c`) : lit le
  compte du réservoir ; employée par `tests/test_wasm.c` pour prouver que le réservoir compte et
  rend juste. Gardée pour l'essai, comme `historique_purger`.

`make analyse SEMGREP=0` ne montre ni relevé nouveau ni disparu après ces changements.

### 3.39 Étape 9, lot 9.3 : révision donnée par le hub (05/12/2026)

Code changé : `src/api/etat.[ch]`, `src/api/pb.[ch]`, `src/ntrip/api_pb.c`, `src/ntrip/service.c`,
`src/ntrip/wasm.c`, essais `tests/test_api_pb.c` (`docs/contrats/admin-protobuf.md` § 6.1).
`outils/analyse-attendu.txt` modifié **en place**, sans re-tri : cinq comptes changés, aucune
ligne nouvelle. Un premier jet apportait un relevé clang-tidy
(`bugprone-not-null-terminated-result` dans `etat.c`) et six comptes de plus dans le code du
caster : **corrigés plutôt qu'écrits ici** (les lignes de la révision sont écrites par un seul
`snprintf` borné, sans tampon ni copie ; la liste des fichiers refusés n'existe qu'une fois, dans
`etat.h` ; le préfixe des lignes de journal n'est plus recopié).

- flawfinder `2 buffer char` (`src/api/etat.h` 1 → 2) : `noms[API_REFUSES_MAX]` de
  `struct api_refus`, un tableau de **pointeurs** vers des textes constants (noms de fichiers du
  contrat), rempli par `api_refus_noter`, qui vérifie la place. Faux positif.
- flawfinder `2 buffer char` (`src/api/pb.c` 2 → 4) et `2 buffer memcpy` (4 → 5) : copies des noms
  de fichiers refusés pour protobuf-c, dont les champs ne sont pas `const` (`refuses[9][16]` et
  ses pointeurs), comme les copies de `fichiers_gardes` déjà relevées. Longueur prise par
  `strnlen` bornée à 15, octet nul posé ; au plus `API_REFUSES_MAX` noms. Faux positifs.
- flawfinder `2 buffer char` (`tests/test_api_pb.c` 8 → 10) et `1 buffer strlen` (2 → 5) : essai du
  fichier d'état avec révision (`essai_texte_revision`) : chemin `f[256]` rempli par `snprintf`
  borné, nom `nom[API_MONTAGE_MAX + 1]` terminé à la main ; `strlen` sur des textes constants du
  fichier d'essai. Faux positifs, comme les autres du fichier.

`make analyse SEMGREP=0` ne montre ni relevé nouveau ni disparu après ces changements de compte.

### 3.40 Harnais `fuzz_reprise` : contrôle des mots de passe (06/12/2026, issue 91)

`fuzz/fuzz_reprise.c` seulement. Le contrôle « aucun mot de passe dans le rapport » refait un
second rapport, avec le fichier où les mots de passe suspects sont recouverts. Un compte de
`outils/analyse-attendu.txt` change, relu :

- flawfinder `buffer strlen` 3 → 6 : longueurs de détails du rapport, de clés et de mots de
  passe ; ce sont des chaînes que le code du rapport et la lecture de l'ancien fichier terminent
  toujours par un octet nul (`strdup`, copie bornée). La longueur de chaque clé n'est prise
  qu'une fois par contrôle.

Le second rapport n'est retenu que s'il a la même forme que le premier (mêmes statuts) ; sinon
un autre caractère de recouvrement est essayé. Avant tout second rapport, une collision des
clés recouvertes est cherchée directement, et la lecture par l'ancien lecteur est comparée ; au
plus 4 seconds rapports par contrôle (relectures de la PR 92).

Aucun autre outil ne relève rien de nouveau sur ce fichier (`make analyse SEMGREP=0`).

### 3.41 Constats de la mission 26 (09/12/2026)

- `cert-err33-c` (clang-tidy, `src/ntrip/service.c`) : 12 au lieu de 13. La ligne de démarrage
  « API d'administration non servie à cette étape », devenue fausse, n'est plus écrite : son
  `fprintf` (valeur rendue non lue, comme les autres lignes de la sortie d'erreur) disparaît.
- `shellcheck` lit en plus `banc/wasm/sources.sh` et `tests/sources_paralleles.sh` : aucun relevé.

### 3.42 VBS : délai réglable avant un nouvel essai (10/12/2026, PR 133)

Clé `vbs.retry_delay` (`ntrip.md` § 6.1). Relevé flawfinder de plus, relu, faux positif :
`tests/test_config.c` (+2 `buffer strlen`, 32 → 34) : `strlen` sur les textes de configuration
littéraux de `essai_vbs_retry_delay` (le texte par défaut et ceux des valeurs admises), toujours
terminés. `outils/analyse-attendu.txt` : un compte changé en place.

## 4. MemorySanitizer

MSan exige que tout le code exécuté soit instrumenté. Avec les bibliothèques du système, 11 des
16 essais unitaires passent ; les 5 autres s'arrêtent à la frontière d'une bibliothèque non
instrumentée (libcrypto `BIO_new_file`, jansson `json_loadb`, libevent `evbuffer_peek`) :
faux positifs de cette frontière. Avec les quatre bibliothèques reconstruites avec
`-fsanitize=memory` (mêmes versions que le système : OpenSSL 3.0.13 `enable-msan no-asm`,
libevent 2.1.12, jansson 2.14, libxcrypt 4.4.36 statique), **les 16 essais passent sans
relevé** ; l'ancien code SHA-crypt (§ 3.1) est bien signalé. Étapes :

```sh
CC=clang-18 CFLAGS="-fsanitize=memory -fsanitize-memory-track-origins=2 -O1 -g" ./configure --prefix=P …
# OpenSSL : ./Configure linux-x86_64-clang --prefix=P enable-msan no-asm no-tests
clang-18 -std=c23 -O1 -g -fsanitize=memory -fsanitize-memory-track-origins=2 -IP/include -Isrc \
  tests/test_X.c tests/harnais.c MODULES -LP/lib -Wl,-rpath,P/lib -lcrypto P/lib/libcrypt.a \
  -ljansson -levent_core -ldl -lpthread -o test_X && ./test_X
```

## 5. AFL++

Complète libFuzzer avec une autre stratégie de mutation, sur les trois lecteurs les plus
exposés : la requête HTTP (réseau), le chunked des sources (réseau), le fichier des comptes des
rovers (empreintes comprises). Mêmes cibles que `fuzz/` (oracles compris), ASan + UBSan. Le
clang d'AFL++ (17) n'a pas `<stdckdint.h>` de C23 : `outils/afl/stdckdint.h` le remplace par
les fonctions intégrées de dépassement (mêmes définitions que l'en-tête de gcc-14), pour cette
compilation seulement. Résultats de la campagne : § 6.

## 6. Résultats de la campagne du 28/11/2026

| Cible | Durée | Exécutions | Entrées gardées (graines : corpus libFuzzer de 60 s) | Plantages | Attentes |
|---|---|---|---|---|---|
| `fuzz_requete` | 25 min | 41,4 millions | 426 (404 au départ) | 0 | 0 |
| `fuzz_chunked` | 25 min | 32,9 millions | 258 (205) | 0 | 0 |
| `fuzz_comptes` | 25 min | 24,1 millions | 522 (413) | 0 | 0 |

Analyse statique : bilan au § 3 (3 vrais défauts corrigés). `make analyse` : 549 relevés
(gcc 1, scan-build 0, clang-tidy 176, cppcheck 10, flawfinder 358, semgrep 0, shellcheck 3,
ruff 1), tous examinés, rien de nouveau ni de disparu. Depuis la PR 10 : 555, avec les 6
relevés de « fonctions ». MemorySanitizer : 16 essais unitaires
sur 16 sans relevé (bibliothèques instrumentées).

## 7. Essai par mutation de l'effacement des secrets

`outils/mutations-memoire.py` retire à son tour chaque effacement d'un secret reçu (ligne
`SOURCE`, en-tête `Authorization`, mot de passe décodé) et joue `tests/service.py`, dont l'essai
cherche les secrets dans la mémoire du caster, sur trois variantes : test (gcc), asan, valgrind.
« Tuée » : l'essai trouve le secret. Le script sort avec le code 1 sur tout résultat autre que
ceux de ce tableau (ou sur une compilation impossible, un outil absent, une référence qui ne
passe pas). Dernier passage : 29/11/2026, 1 h 45, code 0.

| Effacement retiré | test (gcc) | asan | valgrind |
|---|---|---|---|
| aucun (référence) | passe | passe | passe |
| Authorization remplacée ou libérée (`liberer_secret`) | tuée | tuée | tuée |
| ligne de requête | survit (a) | tuée | tuée |
| Authorization (effacer), seul | survit (b) | survit (b) | survit (b) |
| base64 décodé | tuée | tuée | tuée |
| pile du décodage base64 (`v`, `bloc`) | survit (c) | survit (c) | survit (c) |
| mot de passe décodé | tuée (a) | tuée | tuée |
| Authorization, les deux effacements | tuée | tuée | tuée |
| ligne dans le tampon de libevent | survit (a) | tuée | tuée |
| copie de la ligne lue | tuée | tuée | tuée |
| requête non lue à la fermeture, seul | survit (b) | survit (b) | survit (b) |
| requête non lue, les deux effacements | survit (a) | tuée | tuée |
| octets jetés après la réponse | tuée | tuée | tuée |

Survies admises (`SURVIE_ADMISE` dans le script) :

- (a) variante test seulement : avec la glibc, le bloc libéré est souvent réutilisé et réécrit
  avant la lecture de la mémoire, et le reste disparaît de lui-même. ASan et valgrind gardent
  les blocs libérés et le voient. Selon le passage, la mutation est tuée ou survit (« mot de
  passe décodé » : survivante à l'étape 4, tuée au dernier passage) : les deux sont admis ;
- (b) effacement doublé : le même bloc est effacé par un autre effacement, qui suffit. La ligne
  « les deux effacements » prouve que l'un des deux est nécessaire ;
- (c) **non essayé** : sans cet effacement, l'essai ne trouve pas les quelques octets du
  décodage base64 laissés sur la pile (`v[4]`, `bloc` : au plus 3 octets du texte décodé ;
  sans doute réécrits par les appels suivants avant la lecture de la mémoire), et aucun essai
  unitaire ne peut lire la pile d'une fonction finie.
  L'effacement est fait quand même (`src/http/requete.c`), mais rien ne prouve qu'il sert.
