# Évaluation des binaires et du module WebAssembly de MRTKLIB 0.7.20

Date : 08/12/2026. Note de documents seulement : aucun binaire, aucun module et aucun code de
MRTKLIB n'entre dans ce dépôt, et rien ne change dans le banc.

**Question posée :** le banc `bench/mrtklib` peut-il se servir des binaires que MRTKLIB publie
depuis la version 0.7.20, au lieu de compiler MRTKLIB lui-même ?

**Réponse courte : non. On continue à compiler nous-mêmes**, à partir d'un commit épinglé.
**Décision du propriétaire (08/12/2026) : recommandation retenue** (pas de binaire officiel ni de
WebAssembly dans le banc), **et pas d'étape 2 pour le binaire Linux** : il n'est pas exécuté.

**Le module WebAssembly, lui, a ensuite été essayé** dans un navigateur isolé, à la demande du
propriétaire (même jour) : mesures, volet intégration et recommandation dans
[`mrtklib-webassembly.md`](mrtklib-webassembly.md). Ce qui suit reste l'examen statique. Les binaires officiels sont propres à l'examen statique, et leur licence permet de les
redistribuer ; mais leur provenance n'est pas prouvée, et ils ne remplacent pas la compilation,
dont `vbsd` a besoin de toute façon. Détail au § 9.

## 1. Ce qui a été fait, et ce qui ne l'a pas été

| Étape | État |
| --- | --- |
| 1. Examen statique (sans rien exécuter) | **fait**, résultats ci-dessous |
| 2. Exécution dans un conteneur sans réseau, comparaison avec une compilation locale | **pas faite, et elle ne le sera pas** : décision du propriétaire du 08/12/2026 (§ 10) |
| Module WebAssembly dans un navigateur | **fait ensuite**, voir [`mrtklib-webassembly.md`](mrtklib-webassembly.md) |

Pour cet examen statique, aucun fichier téléchargé n'a été exécuté. Les binaires Linux `mrtk` ne
l'ont jamais été. Le module WebAssembly l'a été plus tard, dans l'essai de l'autre note.

## 2. Source et précautions

- Source unique : la version `v0.7.20` du dépôt officiel `h-shiono/MRTKLIB`, publiée le 07/12/2026.
  Lecture seule. Aucun message, aucun commentaire, aucune issue, aucun contact avec le mainteneur.
- Étiquette `v0.7.20` : commit `49b28df4a7d2019eadb3ba56ee4dd2750612a2f1`. L'étiquette est annotée
  mais **pas signée**.
- Cinq fichiers téléchargés depuis la page de la version, chacun dans un dossier neuf et vide, hors
  du dépôt. Les scripts d'examen sont dans un autre dossier ; Python lancé avec `-I`.
- Archives listées avant extraction : aucun lien, aucun chemin absolu, aucun `..`. Extraction dans
  des dossiers neufs, droit d'exécution retiré de tous les fichiers extraits.
- Outils employés : `sha256sum`, `file`, `tar -t`, `readelf`, `objdump -T`, `strings`, `cmp`,
  `diff`, et un petit lecteur de sections WebAssembly écrit pour l'occasion.

## 3. Sommes de contrôle

Le projet publie deux fichiers de sommes : `SHA256SUMS` (archives Linux) et `SHA256SUMS-wasm`.
**Les trois archives téléchargées correspondent aux sommes publiées.**

| Fichier | Taille (octets) | SHA-256 | Conforme |
| --- | --- | --- | --- |
| `mrtk-v0.7.20-linux-x86_64.tar.gz` | 6 785 016 | `56e9a85fc09567a51be0de65874bf519527099cd31a2a9f68bd4521c5e4d0739` | oui |
| `mrtk-v0.7.20-linux-aarch64.tar.gz` | 4 026 695 | `c663c11688903a480ac6aa404599bec5f51df07bae15a6ef045746d532aa8ce0` | oui |
| `mrtk-v0.7.20-wasm.tar.gz` | 809 096 | `e8b93f6f6f264d283faa55a47e317faa00d7ed84141243b41ddf311a47bea8df` | oui |

Sommes des fichiers à l'intérieur (le projet n'en publie pas pour eux) :

| Fichier | Taille (octets) | SHA-256 |
| --- | --- | --- |
| `mrtk` (x86_64) | 23 716 032 | `627d073d0eaa6074385233f43b75bfce165884c2fee6bf391d1cbf8fe15b46ef` |
| `mrtk` (aarch64) | 12 532 736 | `52b3cfb44f414fa45ec9100990f4946a7ebf508ca508556d3f67218ec934f93f` |
| `mrtk.wasm` | 1 737 233 (771 353 une fois compressé par gzip) | `dd08ef401f32d6fa312e0df6945ddb6f20c89d469e8316248e8c0b9f5fa6203a` |
| `mrtk.js` | 82 227 | `ace0c9db6773d65092d160889eb88a591d0bf968ca96ae3e508658d93f12a97a` |

**Limite de cette vérification.** Les sommes sont écrites par la même chaîne de publication que
les archives et rangées au même endroit. Elles prouvent que le téléchargement n'est pas abîmé.
Elles ne prouvent **pas** que les binaires viennent bien du code de l'étiquette : il n'y a ni
signature, ni attestation de provenance, et la recette de publication envoie les fichiers avec
`--clobber`, donc un fichier d'une version peut être remplacé plus tard. Seule une compilation
refaite chez nous, puis comparée, pourrait le montrer ; elle n'est pas faite.

## 4. Les deux binaires Linux

D'après les en-têtes des fichiers (rien n'a été lancé) :

| | x86_64 | aarch64 |
| --- | --- | --- |
| Type | ELF 64 bits, exécutable, lié dynamiquement, sans symboles de débogage | idem |
| Architecture | x86-64 | ARM 64 bits (AArch64) |
| Bibliothèques demandées | `libc.so.6`, `libm.so.6`, `libpthread.so.0`, `librt.so.1` | les mêmes |
| Version de glibc la plus haute demandée | 2.17 | 2.17 |
| Chaîne de version trouvée dans le fichier | `v0.7.20` | `v0.7.20` |
| Compilateurs cités dans le fichier | GCC 8.5.0 et GCC 14.2.1 (Red Hat) | idem |

- Les binaires ne demandent que la bibliothèque C du système. OpenBLAS 0.3.29 (calcul matriciel)
  est inclus dans le fichier, d'après la recette de publication et la notice. C'est cohérent avec
  la documentation, qui annonce « glibc 2.28 ou plus récent, et rien d'autre » (2.17 est ce que
  les binaires demandent vraiment ; 2.28 est ce que le projet garantit, parce qu'il compile dans
  une image à glibc 2.28 : ils demandent donc moins que promis) : Debian 10 et
  suivantes, donc l'image `debian:trixie-slim` du banc conviendrait.
- Le dossier `conf/` des deux archives est **identique, fichier par fichier**, à celui de
  l'étiquette. `LICENSE` et `README.txt` aussi.
- Fonctions système importées qui touchent au réseau ou lancent d'autres programmes : `socket`,
  `connect`, `bind`, `listen`, `accept`, `gethostbyname`, `sendto`, `recvfrom`, `system`, `popen`.
  C'est attendu pour ce logiciel (flux NTRIP et TCP de `mrtk run`, décompression des fichiers par
  des outils externes). S'il fallait un jour les lancer, ce serait dans un conteneur **sans réseau**.

**Durcissement : plus faible que ce que nous exigeons pour nos propres programmes.**

| Protection | Binaires officiels | Notre règle pour le code C du projet |
| --- | --- | --- |
| Adresse de chargement aléatoire (PIE) | **non** (type `EXEC`) | oui |
| Protection de pile (`__stack_chk_fail`) | **absente** | oui |
| `_FORTIFY_SOURCE` (fonctions `*_chk`) | **absent** | oui |
| RELRO complet (`BIND_NOW`) | **non**, RELRO partiel | oui |
| Pile non exécutable | oui | oui |

Ce n'est pas un défaut propre aux binaires : notre compilation actuelle de MRTKLIB
(`cmake -DCMAKE_BUILD_TYPE=Release`, sans option de plus) ne durcit pas davantage. Mais en
compilant nous-mêmes, nous **pouvons** ajouter ces options ; avec le binaire officiel, non.

## 5. Le module WebAssembly

Examiné ici comme un fichier. L'essai dans un navigateur isolé est dans
[`mrtklib-webassembly.md`](mrtklib-webassembly.md).

- Contenu de l'archive : `mrtk.wasm`, `mrtk.js`, `worker.js`, `index.html`, `README.txt`,
  `LICENSE`, `THIRD_PARTY_NOTICES.txt`. `worker.js`, `index.html` et `README.txt` sont identiques
  à ceux de l'étiquette (`packaging/wasm/`).
- `mrtk.wasm` : module WebAssembly version 1, 33 fonctions importées (toutes fournies par
  `mrtk.js`), 11 exportées, noms raccourcis. Fabriqué avec Emscripten 7.0.2 d'après la recette.
- `mrtk.js`, `worker.js`, `index.html` : **aucune adresse Internet en dur**. `mrtk.js` contient le
  code habituel d'Emscripten pour charger `mrtk.wasm` depuis le même site (`fetch`, même origine)
  et un code de prises réseau par WebSocket, non utilisé d'après la documentation (`run` et
  `relay` ne marchent pas dans le navigateur). L'essai dans le navigateur n'a vu aucune
  connexion avec `post` ; `run` et `relay` n'ont pas été lancés.
- Annoncé « expérimental » par le projet, essayé par lui avec Chrome sur macOS seulement.

Limites écrites dans sa documentation, qui comptent pour nous :

- seule la commande `post` est validée ; `run`, `relay` et `cssr2rtcm3` ne fonctionnent pas ;
- **pas de fichiers compressés** (`.gz`, `.Z`, `.zip`, Hatanaka `.crx`) : il faut décompresser
  avant, alors que les jeux IGS et RGP du banc arrivent compressés ;
- calcul matriciel interne, sans LAPACK : 2 à 9 fois plus lent que le binaire natif ;
- mémoire limitée à 4 Go : une journée entière à 1 Hz ne tient pas au-delà d'environ
  48 satellites.

## 6. Licences : peut-on redistribuer depuis nos pages ?

**Oui pour les trois archives, à condition de laisser les fichiers de licence à côté des
programmes.** Aucune licence de type GPL n'est citée dans les notices, et je n'en ai trouvé
aucune mention dans le code de l'étiquette (`src/`, `include/`, `apps/`).

| Composant | Où | Licence | Condition pour redistribuer le binaire |
| --- | --- | --- | --- |
| MRTKLIB (dont le code hérité de RTKLIB, MALIB, MADOCALIB, CLASLIB) | les trois archives | BSD 2 clauses | reproduire les avis de droit d'auteur, les conditions et la clause de non-garantie dans la documentation ou les fichiers fournis avec |
| tomlc99 | les trois archives | MIT | joindre l'avis et le texte de la licence |
| OpenBLAS 0.3.29 | binaires Linux | BSD 3 clauses | comme BSD 2 clauses, et ne pas se servir du nom du projet pour faire sa publicité |
| LAPACK de référence (traduit en C par OpenBLAS) | binaires Linux | BSD 3 clauses modifiée | idem |
| Emscripten (exécution et colle JavaScript) | module WebAssembly | MIT ou NCSA | joindre l'avis et le texte |
| musl libc | module WebAssembly | MIT | joindre l'avis et le texte |
| compiler-rt (LLVM) | module WebAssembly | Apache 2.0 avec exceptions LLVM | joindre le texte de la licence |
| dlmalloc | module WebAssembly | domaine public (CC0) | aucune |

En pratique, si un jour on les propose au téléchargement :

1. redistribuer **l'archive entière, sans la modifier**, ou au moins garder `LICENSE` et
   `THIRD_PARTY_NOTICES.txt` à côté de `mrtk` (ou de `mrtk.wasm` et `mrtk.js`) ; pour une page web
   qui sert le module, un lien visible vers ces deux fichiers, servis depuis le même site ;
2. ajouter une ligne par composant dans `THIRD_PARTY.md` ;
3. ne pas présenter nos pages comme approuvées par MRTKLIB ou OpenBLAS ;
4. cela ne change pas la licence de notre propre code : héberger un programme BSD à côté d'un
   programme AGPL est permis.

Limites : c'est une lecture technique des textes, pas un avis juridique. La liste des composants
est celle que le projet déclare ; je l'ai recoupée avec la recette de publication et le code de
l'étiquette, pas avec le contenu réel des binaires. Et **rien n'est publié** avant l'audit, règle
du projet : cette section répond à la question, elle ne lance aucune publication.

## 7. Formats d'entrée, d'après la documentation de la version

| Commande | Entrées prises en charge |
| --- | --- |
| `mrtk post` (celle du banc) | observations RINEX (versions 2, 3 et 4) ; navigation RINEX ; produits IGS : orbites SP3, horloges CLK, biais Bias-SINEX (OSB) ; antennes ANTEX ; marées océaniques BLQ ; cartes d'ionosphère IONEX ; corrections QZSS L6 (`.l6`, `.l6d`, `.l6e` : CLAS, MADOCA-PPP) ; configuration TOML |
| `mrtk convert` | RTCM 2, RTCM 3, NovAtel OEM4 et OEM3, u-blox, Superstar II, Hemisphere, SkyTraq, Javad, NVS, BINEX, Trimble RT17, Septentrio SBF, Quectel QGC, RINEX |
| `mrtk run` (temps réel) | les mêmes formats de récepteur, par port série, TCP, NTRIP ou fichier ; services CLAS, MADOCA-PPP, Galileo HAS, BeiDou PPP-B2b, SSR de l'IGS |
| `mrtk l6extract` | SBF, UBX, DGS, QGC |
| Module WebAssembly | ceux de `post`, **non compressés** ; le reste est présent mais non validé |

Le banc n'emploie que `mrtk post` avec RINEX, SP3, CLK, OSB et ANTEX : tout est couvert par les
binaires Linux. Fichiers compressés : pris en charge par le binaire natif à l'aide d'outils
externes, d'après la documentation ; non vérifié ici.

## 8. Risques

1. **Provenance non prouvée.** Pas de signature, pas d'attestation, sommes au même endroit que
   les fichiers, remplacement possible après coup (§ 3). Aujourd'hui le banc épingle un commit de
   40 caractères, que personne ne peut changer : c'est plus sûr qu'un fichier de version.
2. **Première version avec binaires**, publiée la veille de cette note. La chaîne de publication
   n'a servi qu'une fois.
3. **Résultats qui peuvent dépendre du processeur.** L'OpenBLAS inclus choisit ses routines selon
   le processeur au démarrage (`DYNAMIC_ARCH`). Il est sur un seul fil, donc le même binaire sur
   la même machine doit redonner le même résultat ; mais deux machines différentes (par exemple
   deux machines de la CI) peuvent donner des derniers chiffres différents. Notre image actuelle
   emploie le LAPACK de référence de Debian, qui n'a pas ce choix. Non mesuré.
4. **Les chiffres du banc bougeraient.** Passer du LAPACK de Debian à OpenBLAS change les derniers
   chiffres ; le projet lui-même écrit que cela peut faire basculer une fixation d'ambiguïté.
   L'historique du banc ne serait plus comparable sans une journée rejouée des deux façons.
5. **Durcissement faible** (§ 4), pour un programme qui lit des fichiers venus d'Internet.
6. **Le binaire ne suffit pas à `vbsd`**, qui a besoin de la bibliothèque et des en-têtes de
   MRTKLIB : l'archive ne contient que l'exécutable `mrtk`. La compilation reste donc nécessaire
   dans le projet, et deux façons d'obtenir MRTKLIB vaudraient deux choses à surveiller.
7. **Module WebAssembly** : expérimental, lent, sans fichiers compressés, validé par le projet
   sur un seul navigateur ; aucun besoin identifié dans le banc.

## 9. Recommandation

**Continuer à compiler nous-mêmes, à partir du commit épinglé.** Raisons, par ordre de poids :

1. le commit épinglé est une preuve de provenance que les binaires n'offrent pas ;
2. `vbsd` impose déjà la compilation : le binaire officiel n'enlève aucun travail, il en ajoute ;
3. garder le même calcul matriciel garde l'historique du banc comparable ;
4. en compilant, on peut durcir le programme ; avec le binaire officiel, non.

**Binaires Linux officiels :** pas dans le banc. Ils auraient pu servir de second témoin, si une
exécution comparée avait montré que notre compilation du même commit donne le même résultat
qu'eux octet pour octet ; le propriétaire a décidé de ne pas faire cette exécution.

**Module WebAssembly :** pas dans le banc. Pour une page « calculer la position de sa base dans
le navigateur », voir l'essai et la recommandation de
[`mrtklib-webassembly.md`](mrtklib-webassembly.md) : il fonctionne, mais pas maintenant.

Constat fait en passant, hors du sujet de cette note : `bench/mrtklib/Dockerfile` épingle encore
MRTKLIB v0.7.17 (`f4d5a02c`) alors que `deploy/docker/vbsd.Dockerfile` est passé à v0.7.19
(`84fca367`), et son commentaire dit « même commit que vbsd ». La PR #121 (« Veille : le banc
MRTKLIB suit v0.7.19 »), déjà ouverte, porte cette correction : rien à faire de plus ici.

## 10. Étape 2 : abandonnée

**Décision du propriétaire du 08/12/2026 : pas d'étape 2, rien n'est exécuté.** Le plan ci-dessous
reste écrit pour mémoire, au cas où la question reviendrait ; rien de ceci n'a été commencé.

1. Un conteneur **sans réseau** (`--network none`), sans aucun secret ni aucune donnée du
   propriétaire, système de fichiers en lecture seule sauf un dossier de résultats.
2. Données publiques seulement (RGP, IGS), téléchargées **avant**, hors du conteneur, puis montées
   en lecture seule.
3. Compilation locale de l'étiquette `v0.7.20` (commit `49b28df4…`), deux fois : avec la recette
   officielle (OpenBLAS 0.3.29 statique, un seul fil) et avec la recette actuelle du banc.
4. Le même jour de mesure rejoué par le binaire officiel et par les deux compilations ; fichiers
   `.pos` comparés **octet pour octet** pour la recette officielle, et en écart chiffré pour la
   recette du banc.
5. Résultats ajoutés à cette note, avec ce qui est identique, ce qui ne l'est pas, et pourquoi.

Deux points qu'il aurait fallu trancher :

- **Quel jour rejouer.** Le seul jour dont les résultats sont écrits dans
  `docs/validation/moteur-vs-mrtklib.md` est le jeu 1, GEONET 3034 (Japon, 21/01/2026, 2 h). Ses
  données sont publiques et fournies avec MRTKLIB, mais ce n'est ni RGP ni IGS. Les jeux IGS et
  RGP sont écrits, sans résultat enregistré sur `main` à ce jour. Proposition : une station IGS du
  jeu 2 (par exemple `ZIM200CHE`), qui respecte la consigne « RGP, IGS ».
- **Comparaison octet pour octet.** Elle n'a de sens qu'avec la même recette et sur la même
  machine (risque 3). Un écart ne voudrait donc pas dire à lui seul que le binaire est faux.

## 11. Ce qui n'est pas prouvé

- Que les binaires sont bien fabriqués à partir du commit de l'étiquette (aucune exécution,
  aucune recompilation comparée).
- Que les binaires donnent des résultats justes, ou les mêmes que notre compilation.
- Que le même binaire donne le même résultat sur deux processeurs différents.
- Que les binaires ne contiennent rien d'autre que ce que la notice déclare.
- Que la lecture des fichiers compressés par le binaire natif marche dans l'image du banc.
- La page de la version elle-même n'a pas pu être lue par l'API de GitHub depuis cette session
  (accès non ouvert) : les fichiers ont été pris par leurs adresses de téléchargement directes,
  et les notes de version lues dans le dépôt, à l'étiquette. Je n'ai donc pas vu si la page liste
  d'autres fichiers que ces cinq-là, ni les empreintes que GitHub affiche à côté de chacun.
