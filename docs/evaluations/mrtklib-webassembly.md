# Essai du module WebAssembly de MRTKLIB 0.7.20, et comment il pourrait être intégré

Date : 08/12/2026. Note et mesures seulement : **aucune intégration n'est faite**, aucun fichier
de MRTKLIB n'entre dans ce dépôt, aucune page du hub ni de la Station n'est modifiée.

Suite de [`mrtklib-binaires.md`](mrtklib-binaires.md) (examen statique, licences, sommes de
contrôle). Le propriétaire a demandé le 08/12/2026 de **tester** le module dans un navigateur et
de dire s'il peut être intégré. Le binaire Linux officiel n'a pas été exécuté.

## 1. Réponse courte

**Le module fonctionne, et bien.** Dans un navigateur isolé, sur un jour complet d'une station
IGS :

- il rend un fichier de positions **identique octet pour octet** à celui de notre compilation
  locale du même commit (2 880 époques, 420 985 octets) ;
- il n'ouvre **aucune connexion** : 0 requête refusée sur 19 essais, et de toute façon aucun
  réseau n'existait autour du navigateur ;
- il calcule le jour en **27 secondes**, avec **293 Mio** de mémoire ;
- sur 11 fichiers abîmés, **aucun plantage** du navigateur, de la page ni du module.

**Recommandation : pas maintenant.** Rien ne s'oppose techniquement à une page « calculer la
position de ma base avec mes propres fichiers, sans rien téléverser ». Mais quatre choses manquent
avant de l'ouvrir à des utilisateurs, et aucune ne dépend du module lui-même (§ 8) : le module est
« expérimental » et n'a qu'une version publiée ; il ne lit pas les fichiers compressés, qui sont
la forme habituelle des fichiers RINEX ; il rend des positions fausses **sans aucun message**
quand un fichier de produits est abîmé ; et nos pages n'ont pas encore de CSP.

## 2. Comment l'essai a été fait

| Point | Ce qui a été fait |
| --- | --- |
| Fichiers du module | archive `mrtk-v0.7.20-wasm.tar.gz` de la version officielle ; somme SHA-256 vérifiée contre `SHA256SUMS-wasm` **avant** extraction, dans un dossier neuf ; droit d'exécution retiré |
| Seconde vérification | le serveur d'essai recalcule la somme de `mrtk.wasm` et de `mrtk.js` à chaque envoi et refuse de les servir si elle change |
| Navigateur | Chromium 158 sans écran (Playwright 1.63), celui de l'environnement de travail |
| Réseau, 1ʳᵉ barrière | navigateur lancé dans un espace réseau vide (`unshare -n`) : seule l'interface locale 127.0.0.1 existe, aucune route vers l'extérieur |
| Réseau, 2ᵉ barrière | tout le trafic du navigateur passe par un mandataire écrit pour l'essai : il sert le seul site fictif `http://mrtk.test/` depuis des dossiers locaux, **refuse et journalise** tout le reste (autre site, `CONNECT`, WebSocket) |
| Données | publiques seulement : station IGS `ZIM200CHE` (Zimmerwald, Suisse), 21/01/2026, 24 h à 30 s ; éphémérides radiodiffusées (BKG) ; orbites, horloges, biais et SINEX finaux de CODE ; `igs20.atx`. Téléchargées avant, hors du navigateur. Aucune donnée du propriétaire, aucun secret |
| Réglages | ceux du banc : `conf/igs/rnx2rtkp_igspppar.toml` de MRTKLIB (PPP-AR statique, GPS + Galileo, masque 15°), antenne lue dans l'en-tête RINEX, `-ts` et `-te` donnés |
| Compilation locale | étiquette `v0.7.20`, commit `49b28df4a7d2019eadb3ba56ee4dd2750612a2f1`, deux fois : calcul matriciel interne (comme le module), puis LAPACK de référence du système (comme le banc). Lancées sans réseau |
| Machine | conteneur de travail, 4 cœurs Intel Xeon 2,1 GHz, 15 Go |

Deux pages ont servi : la page d'exemple **telle que fournie** (`index.html` et `worker.js` de
l'archive), et une page de mesure écrite pour l'essai, qui fait la même chose en chronométrant
chaque étape et en lisant la taille de la mémoire du module. Les scripts sont dans
[`mrtklib-webassembly-annexe.md`](mrtklib-webassembly-annexe.md).

## 3. Mesures

### Chargement et taille

| Mesure | Valeur |
| --- | --- |
| Le module charge ? | **oui** : `mrtk --version` répond `MRTKLIB ver.0.7.20 git v0.7.20` |
| `mrtk.wasm` | 1 737 233 octets ; 770 658 compressé (gzip) |
| `mrtk.js` | 82 227 octets ; 22 495 compressé |
| `worker.js` + `index.html` d'exemple | 2 169 + 3 160 octets |
| Total à télécharger par le visiteur | 1,82 Mo, soit **0,80 Mo** si le serveur compresse |
| Requêtes de la page d'exemple | 4, toutes vers le même site : `/`, `worker.js`, `mrtk.js`, `mrtk.wasm` |
| Lecture de `mrtk.wasm` depuis le serveur local | 12 à 34 ms |
| Mise en route du module dans l'ouvrier | 17 à 42 ms |
| Mémoire prise au démarrage | 128 Mio |

Ces temps sont ceux d'un serveur local : sur Internet, le temps de chargement sera surtout celui
du téléchargement de 0,8 Mo.

### Un jour d'observations (24 h à 30 s, 2 880 époques, PPP-AR)

| | Module dans le navigateur | Compilation locale, calcul interne | Compilation locale, LAPACK |
| --- | --- | --- | --- |
| Temps de calcul | **26,3 à 27,9 s** (3 essais) | 26,6 s | 26,7 s |
| Copie des 7 fichiers en mémoire (141 Mo) | 0,2 à 0,4 s | sans objet | sans objet |
| Mémoire du programme | **293 Mio** (mémoire du module en fin de calcul) | 101 Mio (pic) | 102 Mio (pic) |
| Mémoire de tout le navigateur | pic à 700 à 900 Mio, dont environ 375 Mio avant le calcul | sans objet | sans objet |
| Époques rendues | 2 880 | 2 880 | 2 880 |
| Ambiguïtés fixées | 2 872 (99,7 %) | 2 872 | 2 872 |
| Code de retour | 0 | 0 | 0 |

Le module est donc **aussi rapide** que le programme natif sur ce calcul. La documentation de
MRTKLIB annonçait 2 à 9 fois plus lent : c'était par rapport à un binaire lié à OpenBLAS, sur
d'autres jeux. Sur notre machine et ce jeu, LAPACK n'apporte rien.

### Résultat comparé

| Comparaison | Résultat |
| --- | --- |
| Module (page fournie) contre compilation locale à calcul interne | **identique octet pour octet** (SHA-256 `1b6de5269c091fb123b3c4aa663c0fea9465fec8033cdb427447a53895455fc2`) |
| Module rejoué deux fois avec la page de mesure | identique octet pour octet les deux fois |
| Module contre compilation locale avec LAPACK (recette du banc) | 2 époques sur 2 880 diffèrent, de **0,1 mm** au plus ; aucun statut ne change |
| Moyenne de la dernière heure contre le SINEX final de CODE | dX −13,3 mm, dY +6,2 mm, dZ −11,5 mm, soit **18,6 mm** en 3D (hauteur d'antenne nulle dans l'en-tête) |
| Module contre compilation locale sur un fichier de biais abîmé | lignes de positions identiques octet pour octet là aussi |

L'écart à la référence est celui de MRTKLIB lui-même, pas du module : la compilation locale donne
exactement les mêmes chiffres.

### Formats d'entrée essayés

| Entrée | Résultat dans le navigateur |
| --- | --- |
| Observations RINEX 3.04 mixtes, non compressées | **lu** |
| Navigation RINEX 3 combinée multi-constellation (`BRDC…MN.rnx`) | **lu** |
| Orbites SP3, horloges CLK à 30 s, biais Bias-SINEX (OSB), ANTEX `igs20.atx` complet (61 Mo) | **lus** |
| Configuration TOML | **lue** |
| Positionnement simple, observations + navigation seules (`-p 0`, 2 h) | **marche** : 240 époques en 3,5 s, 154 Mio |
| Observations en Hatanaka (`.crx`) | **non lu** : « error : no obs data », code de retour 0 |
| Observations compressées (`.rnx.gz`) | **non lu** : même message, code de retour 0 |

Non essayés, faute de fichiers publics sous la main ou de temps : RINEX 2, RINEX 4, fichiers L6
(CLAS, MADOCA), IONEX, BLQ, et les commandes autres que `post` (`convert`, `l6extract`…), que le
projet dit lui-même « présentes mais non validées ». `--help` liste toutes les commandes, y
compris `run` et `relay`, qui ne peuvent pas marcher dans un navigateur.

### Fichiers abîmés

Onze cas, chacun sur le jour complet. Dans **tous** : pas de plantage du navigateur, pas de
plantage de la page, la page répond encore après, aucune requête sortante, fin en moins de 30 s.

| Fichier abîmé | Code de retour | Ce que rend le module |
| --- | --- | --- |
| Observations coupées à 40 % | 0 | 1 169 époques, **identiques** à celles du fichier sain |
| Observations, 1 octet sur 200 remplacé au hasard | 0 | 27 époques, toutes fausses (jusqu'à 5 m d'écart), sans message |
| Observations : 5 Mio de hasard | 0 | rien ; « error : no obs data » |
| Observations vides | 0 | rien ; même message |
| Observations : en-tête sain, corps au hasard | 0 | rien ; même message |
| Navigation, 1 octet sur 200 remplacé | 0 | 39 époques, fausses (jusqu'à 229 m), sans message |
| Orbites SP3, 1 octet sur 200 remplacé | 0 | aucune époque, sans message |
| Horloges coupées à 40 % | 0 | 2 880 époques, écart de 16 mm au plus, sans message |
| **Biais OSB, 1 octet sur 200 remplacé** | 0 | 2 880 époques, **jusqu'à 2,27 m d'écart**, 108 fixées au lieu de 2 872, **sans message** |
| **ANTEX coupé à 40 %** | 0 | 2 880 époques, **jusqu'à 0,53 m d'écart**, sans message |
| Configuration : 5 Mio de hasard | −1 | rien ; « TOML parse error … line 1 » |

**Le point à retenir : le module ne plante pas, mais il ne prévient pas.** Sauf pour la
configuration, le code de retour est 0 même quand il n'a rien lu ou quand le résultat est faux de
plusieurs mètres. Ce n'est pas propre au WebAssembly : le programme natif rend exactement les
mêmes lignes et le même code de retour. Une page qui s'en sert doit donc contrôler elle-même le
résultat (§ 6).

## 4. Ce que dit le journal du réseau

- 19 lancements du navigateur ; 201 requêtes vues par le mandataire, **toutes** vers
  `http://mrtk.test/` et servies depuis des dossiers locaux ; **0 requête refusée**, 0 `CONNECT`,
  0 WebSocket, 0 fichier demandé qui n'existait pas.
- Le navigateur tournait dans un espace réseau vide : même une requête qui aurait échappé au
  mandataire n'aurait eu nulle part où aller.
- Limite : cela vaut pour la commande `post`, `--version` et `--help`, avec ces fichiers. Le code
  de prises réseau par WebSocket présent dans `mrtk.js` n'a pas été sollicité par ces commandes ;
  `run` et `relay` n'ont pas été lancés.

## 5. Volet intégration : où, et comment

Par écrit seulement. Rien de ceci n'est fait.

### Où cela aurait sa place

Une page **« Calculer la position d'une base avec ses propres fichiers »** : l'utilisateur choisit
son fichier RINEX d'un jour, la page calcule dans son navigateur, affiche la position et son
incertitude, et propose le fichier de résultat. **Aucun fichier d'observations ne quitte son
ordinateur.**

Le hub a déjà un levé absolu calculé côté serveur (`survey`, 24 h d'enregistrement, PPP). La page
n'apporte donc pas une capacité nouvelle : elle apporte la **confidentialité** (rien à téléverser)
et elle sert à quelqu'un qui n'a pas encore de base reliée au hub. C'est un outil d'appoint, pas
un remplacement du levé du hub ni du moteur du projet.

### Comment les fichiers seraient fournis

- `mrtk.wasm` et `mrtk.js` **copiés dans le dépôt**, dans un dossier à eux, avec `LICENSE` et
  `THIRD_PARTY_NOTICES.txt` de l'archive à côté, et une ligne par composant dans `THIRD_PARTY.md`
  (MRTKLIB BSD-2, tomlc99 MIT, Emscripten MIT/NCSA, musl MIT, compiler-rt Apache-2.0 avec
  exceptions LLVM).
- **Somme SHA-256 épinglée** dans le dépôt, vérifiée par un essai de la CI ; dans la page,
  attribut d'intégrité (SRI) sur `mrtk.js` et vérification de la somme de `mrtk.wasm` par la page
  avant de le lancer.
- **Jamais chargés depuis un site tiers**, ni GitHub, ni un CDN : servis par le hub, même origine.
- Notre propre page et notre propre ouvrier, écrits pour le projet ; `index.html` et `worker.js`
  de l'archive ne sont que des exemples.
- Une vraie garantie de provenance demanderait de **recompiler le module nous-mêmes** avec
  Emscripten 7.0.2 épinglé, et de comparer. Non fait ici (§ 9).
- La veille des outils (`scripts/veille-outils.toml`) suivrait la version, comme pour `vbsd`.

### Les produits (orbites, horloges, biais, antennes)

Le calcul précis a besoin de quatre fichiers publics en plus du RINEX : SP3, CLK, OSB et ANTEX.
Deux façons de les fournir :

1. **servis par le hub**, qui les télécharge déjà pour son levé (même origine, donc compatible
   avec « jamais depuis un site tiers ») ; le navigateur ne dit alors au hub que **le jour**
   demandé, pas la position ni les mesures ;
2. choisis par l'utilisateur sur son disque : confidentialité totale, mais peu praticable.

Choix recommandé : le premier. Sans produits, la page peut toujours faire un positionnement
simple (quelques mètres), ce qui ne répond pas au besoin.

### Confidentialité

- Les observations restent dans le navigateur : c'est l'intérêt de la page, et l'essai le
  confirme pour `post`.
- Ce que le hub apprend quand même : qu'un visiteur a ouvert la page, et pour quel jour il a
  demandé des produits. À écrire tel quel dans l'aide de la page.
- La garantie « rien ne sort » doit être tenue par la **CSP de la page**, pas seulement par la
  bonne conduite du module (voir ci-dessous).
- Rien n'est conservé côté serveur : la règle des 6 mois et de la purge ne s'applique à aucune
  donnée nouvelle. La page ne doit rien écrire dans le stockage du navigateur.

### CSP des pages

Constat : aujourd'hui le hub ne pose **aucune CSP** (point F-09 de l'audit extérieur, documenté par
`crates/hub/tests/audit_exterieur.rs`). C'est un préalable.

La page aurait sa propre CSP, plus stricte que le reste du back-office :

```
default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self';
connect-src 'self'; style-src 'self'; img-src 'self'; base-uri 'none'; form-action 'none';
frame-ancestors 'none'
```

- `'wasm-unsafe-eval'` est nécessaire pour compiler le WebAssembly ; il n'autorise pas `eval`.
- `connect-src 'self'` : même si le module ou une bibliothèque essayait d'ouvrir une connexion
  (HTTP ou WebSocket) vers un autre site, le navigateur la refuserait. C'est ce qui remplace, en
  production, le mandataire de l'essai.
- Pas de `'unsafe-inline'` : le script de la page d'exemple est écrit dans le HTML, le nôtre
  serait dans un fichier.
- Non vérifié : que `mrtk.js` tourne bien sous cette CSP exacte (§ 9).

### Taille des pages

- 0,80 Mo de plus à télécharger (compressé), **seulement** pour qui ouvre cette page : le module
  est chargé à la demande, jamais avec la page d'accueil. Pour comparaison, `index.html` du hub
  pèse 0,62 Mo et le dossier `static` 7,4 Mo.
- Côté visiteur : compter 300 Mio de mémoire pour un jour à 30 s, davantage avec les copies des
  fichiers. Un jour à 1 Hz ne tient pas (limite écrite par le projet) : la page devrait ramener le
  calcul à 30 s (`-ti 30`). Sur téléphone : non essayé.

### Hub Rust et hub C

- Page **partagée** : des fichiers statiques (HTML, JS, WebAssembly), sans calcul côté serveur.
- **Aucune ligne de Rust nouvelle.** Le réglage du back-office, la CSP de la page et le service
  des produits du jour seraient écrits dans le **hub C** seulement, en C23, éteints par défaut.
  Avec le hub Rust, la page dirait « disponible avec le hub C », comme l'onglet « Points virtuels
  (NEAR) ».
- Le moteur du projet n'est pas touché, et le banc non plus.

### Ce qui serait paramétrable dans le back-office

Un onglet « Calcul dans le navigateur », avec son aide :

| Réglage | Choix | Recommandé, et pourquoi |
| --- | --- | --- |
| Page activée | oui / non | **non** par défaut : le module est expérimental, et une nouveauté est éteinte tant qu'on ne l'a pas décidée |
| Qui peut l'ouvrir | administrateurs / utilisateurs connectés / tout le monde | **utilisateurs connectés** : pas de charge anonyme sur le service des produits |
| Produits servis par le hub | oui / non | **oui** : sans eux, pas de position précise ; le hub ne reçoit que le jour demandé |
| Pas de calcul | 30 s / celui du fichier | **30 s** : mémoire et temps bornés, et c'est le pas du levé |
| Taille maximale d'un fichier | en Mo | **200 Mo** : au-delà, le navigateur risque de manquer de mémoire |
| Contrôles du résultat | seuils de fixation et d'incertitude | **activés** : le module ne signale pas un résultat faux (§ 3) |

L'aide dirait : ce qui reste sur l'ordinateur, ce que le hub voit, que le résultat est indicatif
et ne remplace pas le levé du hub, et la version exacte du module avec sa somme.

## 6. Ce que notre page devrait faire elle-même

Le module ne le fait pas, les essais le montrent :

1. **Refuser ou décompresser** les fichiers `.gz`, `.Z`, `.crx` : le module répond seulement « no
   obs data ». Le `.gz` se décompresse dans le navigateur sans bibliothèque
   (`DecompressionStream`). Le Hatanaka (`.crx`), forme habituelle des fichiers RGP et IGS,
   demande un outil de plus : à décider, avec sa licence.
2. **Ne pas se fier au code de retour**, qui vaut 0 même sans résultat.
3. **Contrôler le résultat** : nombre d'époques attendu, taux de fixation, incertitude finale,
   écart à la position approchée de l'en-tête ; sinon afficher « résultat non fiable ».
4. **Vérifier les produits avant de les donner au module** (somme connue du hub) : un fichier de
   biais ou d'antennes abîmé donne une position fausse de 0,5 à 2 m, sans message.
5. Un ouvrier neuf par calcul, arrêté s'il dépasse un délai.

## 7. Risques

1. **Expérimental, une seule version publiée** (07/12/2026), essayée par le projet sur un seul
   navigateur. L'interface entre `mrtk.js` et la page peut changer.
2. **Provenance** : sommes conformes, mais ni signature ni attestation, et pas de recompilation
   comparée du module.
3. **Résultats faux sans message** sur entrée abîmée (§ 3).
4. **Fichiers compressés non lus.**
5. **Mémoire** : 300 Mio pour un jour à 30 s ; limite de 4 Go ; téléphones non essayés.
6. **Un seul navigateur essayé par nous** : Chromium 158 sans écran, sur un PC. Firefox et Safari
   non essayés.
7. **Deux moteurs en vue de l'utilisateur** : MRTKLIB dans cette page, le moteur du projet dans le
   levé du hub. Deux positions un peu différentes pour une même base demanderont une explication.
8. Fonctions inutiles embarquées (`run`, `relay`, prises réseau) : à neutraliser par la CSP.

## 8. Recommandation

**Pas maintenant.** Le module tient ce qu'il promet et l'intégration est faisable sans toucher au
Rust. Mais l'ouvrir aux utilisateurs demande d'abord, dans cet ordre :

1. une **CSP** sur les pages du hub (F-09), sans laquelle la promesse « rien ne sort » ne repose
   que sur la bonne conduite du module ;
2. la **lecture des fichiers compressés** (gzip, puis décision sur Hatanaka) ;
3. les **contrôles du résultat** du § 6 ;
4. une **deuxième version** du module en amont, pour voir si l'interface tient, et un essai sur
   Firefox, Safari et un téléphone.

Quand ces quatre points sont réglés : intégrer dans le hub C, éteint par défaut, comme décrit au
§ 5. Aucun de ces points n'est commencé.

## 9. Ce qui n'est pas prouvé

- Que le module est bien fabriqué à partir du commit de l'étiquette : pas de recompilation avec
  Emscripten. L'égalité octet pour octet des résultats sur un jour va dans ce sens, sans le
  prouver.
- Le comportement sur d'autres jours, d'autres stations, d'autres récepteurs, d'autres modes
  (cinématique, RTK, CLAS, MADOCA) : **un seul jour, une seule station**.
- Firefox, Safari, téléphones, machines à peu de mémoire.
- Les formats non essayés (RINEX 2 et 4, L6, IONEX, BLQ) et les commandes autres que `post`.
- L'absence de connexion pour les commandes non lancées (`run`, `relay`, `cssr2rtcm3`).
- Que le module tourne sous la CSP proposée au § 5.
- La mémoire du navigateur est une lecture de la mémoire résidente de ses processus, toutes les
  250 ms : ordre de grandeur, pas mesure fine. La mémoire du module (293 Mio) est exacte.
- Les temps viennent d'un conteneur à 4 cœurs ; un PC d'utilisateur peut être plus lent.
- La licence : lecture technique des textes, pas un avis juridique.

Reste de l'essai dans l'environnement de travail, hors du dépôt : un lien `/in` créé pour que la
compilation locale voie les mêmes chemins que le module. Il disparaît avec le conteneur.
