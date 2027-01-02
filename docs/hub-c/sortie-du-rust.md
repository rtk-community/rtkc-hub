# Sortie du Rust du hub

Le hub C (`c/rtkc-hub`) est en service ; le hub Rust (`crates/hub`) ne tourne plus nulle part. Il
sert encore de référence aux preuves de parité. Ce document dit ce qui dépend encore de lui, ce
qui a été figé (ses résultats enregistrés une fois, puis relus sans lui), ce qui ne peut pas
l'être, et ce qu'il reste à faire avant de retirer `crates/hub` (PR à part, avec l'accord du
propriétaire).

Le dernier état comparé en direct avec le Rust est gardé dans
[instantane-parite.md](instantane-parite.md).

## État du retrait des générateurs

Les onze jeux de référence publiés restent dans `c/rtkc-hub/tests/reference-rust`.
Les anciennes commandes de production citées dans les mesures historiques ont été
retirées. Pour vérifier le contenu, lancer `make reference-rust-check` depuis
`c/rtkc-hub`. Le contrôle `make sans-rust-check` vérifie aussi la présence des
commandes de rejeu et l’absence des anciennes commandes de génération.

| Ce qui était produit | Contrôle conservé |
| --- | --- |
| SQL, gabarits HTML, outils MCP et routes | `sql-rust-check`, `pages-check`, `mcp-tools-check`, `routes-check` |
| Commandes de transformation et calculs GNSS | `compare-transform-fige`, `compare-gnss-fige` |
| Intégration du Hub | `verif-integration-c`, `contre-integration-c` et leurs 31 scénarios |
| Relevés du banc, des pages et de la pile | `banc`, `verif-csp`, `verif-hub-complet` |
| Effets des programmes et échanges enregistrés | `rust-fige-check`, `oracle-fige-check` et les cibles Valgrind correspondantes |

## Comment vérifier les trois remplacements

Le Hub utilise déjà les bibliothèques C. Une construction réussie ne suffit
pas pour effacer les anciens programmes qui servent encore aux essais.

| Bibliothèque | Preuve disponible en C | Condition à remplir avant retrait |
| --- | --- | --- |
| `crates/hub` | `c/rtkc-hub`, les 31 scénarios de `verif-integration-c` et les rejeux ci-dessus | Valider `essai-flotte-empreinte` et les [assertions du client Station](liaisons-station-c.md). Conserver les comparaisons directes d’authentification, de contrôle qualité et de services tant que leurs exigences ne sont pas toutes reprises. |
| `gnss-engine` | `c_port/engine`, archive `libgnss_engine.a`, 298 611 cas vérifiés par `preuves-moteur` | Remplacer les usages de `station-core`, notamment RINEX et les données du récepteur. Couvrir aussi les deux comparaisons de `c/rtkc-net` (`parite`, `parite-gnss-net`) et les producteurs d’entrées. |
| `gnss-vrs` | `c_port/vrs`, archive `libgnss_vrs.a`, 36 446 cas et contrôle réseau `banc-reseau-c` | Conserver `gv-jeux`, `gnss-vrs-ref`, les 265 cas de commandes, la comparaison exacte des réponses et journaux réseau et `banc-repetition` jusqu’à couverture équivalente. |

Depuis `c_port`, `make controles-c` exécute les contrôles du codec, du moteur et
de la station virtuelle sans archive. `make banc-reseau-c` démarre uniquement le
programme C sur la boucle locale. Il vérifie les échanges NTRIP, les changements
de tuile, les trames 1005, 1077 et 1097, la position calculée indépendamment à
partir du centre de la tuile et les fichiers d’état du contrat 22. Quatre
contre-épreuves altèrent le flux, dont une coordonnée avec CRC recalculé.
La comparaison octet par octet avec le service Rust reste dans `banc-reseau`.

### Comparer les calculs sans compilateur Rust

Préparer les deux [archives d’entrées du moteur et de VRS](../../c_port/gel/LISEZ-MOI.md)
une fois avec `make preparer-preuves`. Les conserver hors du dossier de construction.
Elles ne contiennent aucune réponse. Le codec produit déjà ses entrées en C.
Une fois les archives disponibles, exécuter dans `c_port`

```sh
make GEL_ENTREES=/chemin/des/entrees preuves-moteur
```

1. La copie de calcul dans `build/conventions` applique les conventions SSR du
   témoin et l’ordre des lignes RINEX antérieur à `068580a6`. Le pilote exige
   les empreintes publiées des entrées, des sorties, des blocs et du fichier
   entier pour chaque corpus. Une différence arrête le rejeu de ce corpus.
2. Les exécutables construits avec les sources courantes sont testés à leur tour.
   Le banc exige les refus de version 7 et d’époque hors semaine des messages
   IGS 4076 (`b7e8fa59`) et les erreurs d’ordre des lignes PGM en RINEX 4.
   Les règles se déduisent des entrées. Elles ne lisent pas les réponses du
   programme testé. Le banc direct avec Rust vérifie les mêmes empreintes
   brutes avant d’appliquer ces règles.
3. Le premier passage couvre les 631 937 cas. Le second contrôle 296 880 cas de
   codec et 36 446 cas VRS. Le moteur passe deux fois, avec 296 569 cas dans les
   conventions actuelles et 298 609 dans la variante C `test_engine-rust`.
   Les 2 042 puis 2 cas non transposables du filtre SSR restent vérifiés lors
   du premier passage. La répartition par fonction est exigée. Les deux
   lectures ne s’additionnent pas.

## Mesures et état initial

- **Gain de temps attendu en retirant le Rust de la tâche « Hub C contre hub Rust » : 41 à 47 s
  par passage** (moyenne 43,8 s sur six passages réussis du 20 au 22/12/2026), sur 48 à 65 min,
  **soit environ 1,4 %**. C'est tout : `make check EXIGER_RUST=1` ne lance déjà plus aucun
  programme Rust.
- Les 41 à 47 s sont la construction du hub Rust (`cargo build -p rtkc-hub --bin backoffice --bin
  hubctl`, 26 à 39 s avec le cache), l'installation de la chaîne Rust et la restauration du cache
  (4 à 9 s). Le programme construit n'est lu par aucune étape : `make check` n'emploie pas `$(RUST)`,
  et `make verif-csp RUST=…` relit les réponses figées du Rust (le chemin donné est ignoré : l'essai
  passe avec un chemin qui n'existe pas, 643 vérifications, 0 échec).
- `EXIGER_RUST=1` est sans effet aujourd'hui : avec `crates/hub` présent, la liste des commandes de
  `make check` est identique avec et sans (`make -n -B check`, comparées ligne à ligne).
- Nouveau contrôle dans `make check` : `make sans-rust-check` (outil
  `tools/sans_rust_check.py`, contre-épreuve `tools/essai_sans_rust_check.py`) le prouve à chaque
  passage, pour qu'une comparaison au Rust vivant ne puisse pas revenir sans qu'on le voie.
- Deux comparaisons au bit près qui n'existaient qu'en direct (à la main, jamais sur la CI) sont
  figées et entrent dans `make check` : `compare-transform-fige` (40 000 cas) et
  `compare-gnss-fige` (45 380 cas), mêmes cas que la comparaison en direct. **Elles ajoutent du
  temps** : 1 min 53 s et 1 min 40 s ici, l'une après l'autre (sur la CI, avec `-j4`, l'effet sur
  la durée de la tâche n'est pas mesuré). Avec elles, la tâche ne raccourcit donc pas : elle
  vérifie plus, pour à peu près le même temps. Les retirer de `make check` (une ligne chacune)
  garderait les 44 s, mais elles ne tourneraient plus qu'à la main.

## Ce que coûte la tâche, étape par étape (journaux de la CI)

Tâche « Hub C contre hub Rust (normes, essais, intégration) » de `.github/workflows/c23-preuves.yml`,
durées lues dans l'API de GitHub (début et fin de chaque étape), passages réussis :

| Passage | Total | Outils et PostgreSQL | Rust (chaîne + cache + construction) | Normes | `make check` | `verif-csp` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 51001139278 | 51 min 09 s | 45 s | 0 + 7 + 37 s = **44 s** | 3 min 17 s | 43 min 51 s | 2 min 21 s |
| 50910931801 | 51 min 23 s | 38 s | 0 + 4 + 39 s = **43 s** | 3 min 31 s | 44 min 04 s | 2 min 18 s |
| 50902902039 | 51 min 36 s | 44 s | 0 + 4 + 37 s = **41 s** | 3 min 22 s | 44 min 25 s | 2 min 18 s |
| 50871593855 | 48 min 14 s | 42 s | 0 + 6 + 38 s = **44 s** | 3 min 09 s | 41 min 09 s | 2 min 19 s |
| 50843864761 | 51 min 47 s | 31 s | 1 + 5 + 38 s = **44 s** | 3 min 21 s | 44 min 44 s | 2 min 16 s |
| 50683645378 | 65 min 13 s | 35 s | 1 + 8 + 38 s = **47 s** | 2 min 49 s | 58 min 24 s | 2 min 28 s |

Journal du passage 51001139278 : `Compiling rtkc-hub … Finished dev profile in 37.34s` (le cache
garde les dépendances ; seuls gnss-codec, ntrip, horodate, rtkc-pairing, gnss-engine et rtkc-hub
sont recompilés). Aucun passage sans cache n'a été trouvé dans la période : le coût d'une
construction à froid (après un changement de `Cargo.lock`) n'est **pas mesuré**.

Le reste de la tâche est le C : `make check` (40 à 58 min) fait les essais unitaires sous ASan et
UBSan, les essais de bout en bout sur des bases PostgreSQL jetables et les essais de l'interface
dans Chromium. Les journaux mêlent les essais lancés en parallèle (`-j4`) : on ne peut pas y
séparer proprement la part de Chromium. Ce qui est sûr : la part du Rust dans `make check` est
nulle.

Sur la machine de ce travail (4 cœurs, partagés) : le programme `backoffice` du hub Rust n'a pas
été construit (la place disque manquait au début) ; deux oracles l'ont été, `oracle-transform` en
13 min 42 s à froid et `oracle-gnss` en 1 min 38 s ensuite (dépendances déjà construites), pour
figer leurs comparaisons. Les contrôles figés de `make check` y ont été chronométrés (tableaux
suivants).

## Inventaire : les cibles de `make check` liées au Rust

Aucune ne lance le Rust. Toutes lisent `c/rtkc-hub/tests/reference-rust/` (un dossier par jeu,
chacun avec son `LISEZ-MOI` : commande, commit du Rust, date, somme SHA-256 de chaque fichier),
vérifié par `tools/reference_rust.py`.

| Cible | Ce qu'elle compare | Référence figée | Cas en direct (dernier passage avec le Rust) | Cas aujourd'hui (figé) | Temps ici |
| --- | --- | --- | --- | --- | ---: |
| `reference-rust-check` | sommes de tous les jeux figés ; contre-épreuve (jeu abîmé, fichier en plus ou en moins) | tous | — | 11 jeux, 154 fichiers, 0 défaut (9 avant ce travail) ; 28 cas de contre-épreuve | 2,2 s |
| `version-check` | numéro porté par les références et les programmes des preuves | `verif-hub-complet` | — | 1 | 0,1 s |
| `sql-rust-check` | texte des requêtes SQL reprises du Rust (`src/sql_rust.h`) | `sql-rust` | 587 | 587 | 0,2 s |
| `pages-check` | gabarits des pages HTML du Rust (`src/pages_rust.h`) | `pages-rust` | 18 gabarits | 18 | 0,1 s |
| `mcp-tools-check` | table des outils MCP (`src/mcp_tools.h`) | `mcp-tools` | 18 outils | 17 (18 jusqu'au 27/12/2026 : `reports` retiré du C, écart voulu, référence refigée) | 0,2 s |
| `routes-check` | routes du routeur Rust dans la table C, même ordre | `routes` | 270 | 270 (et 197 propres au C) | 0,5 s |
| `rust-fige-check`, `oracle-fige-check` | essais des outils de rejeu du Rust figé (`tools/rust_fige.py`, `tools/oracle_fige.py`) | — | — | 8 et 11 cas | 0,2 et 1,5 s |
| `compare-transform-fige` (nouveau) | relais transformateur au bit près : règles, flux RTCM, transformations, grilles | `oracle-transform` (15,9 Mo) | 40 000 cas + 10 fixes, 0 écart (`compare-transform`, 3 min 19 s) | 40 000 cas + 10 fixes, 0 écart | 1 min 53 s |
| `compare-gnss-fige` (nouveau) | calculs GNSS au bit près : RINEX, gzip, Hatanaka, GGA, PPK, moteur, fichiers écrits | `oracle-gnss-compare` (11,3 Mo) | 45 380 cas, 0 écart (`compare-gnss`, 1 min 50 s) | 45 380 cas, 0 écart | 1 min 40 s |
| `banc-controle` | essais des outils du banc (aucune comparaison au Rust) | — | — | — | — |
| `sans-rust-check` (nouveau) | aucune commande de `normes`, `check`, `verif-csp` ne lance le Rust | — | — | 2 445 lignes de commande, 168 scripts ; contre-épreuve 9 cas | 3 s + 0,7 s |

Et l'étape suivante de la tâche :

| Cible | Ce qu'elle compare | Référence figée | Cas en direct | Cas aujourd'hui | Temps |
| --- | --- | --- | --- | --- | ---: |
| `verif-csp` | en-têtes de sécurité, parité des pages avec le Rust, Chromium en mode bloquant | `verif-csp` (26 réponses du Rust) | 726 vérifications, dont 180 dans Chromium | 643, dont 204 dans Chromium | 2 min 47 s ici, 2 min 16 s à 2 min 28 s sur la CI |

Écart de nombre pour `verif-csp`, expliqué : les contrôles du navigateur qui ne décrivent que le Rust
(F-09 non corrigée dans le Rust) ne sont pas rejoués sans lui (ils n'essaient pas le C), et quatre
corps de page (`/manuel` et `/help`, deux hubs C) sont marqués « NON COMPARÉ » dans cette copie
publique, avec leur raison (texte changé à la publication par la marque et l'anonymisation).

## Hors de `make check` : les autres preuves qui touchent au Rust

| Cible | Ce qu'elle compare | Lance le Rust ? | Figée ? | Où elle tourne |
| --- | --- | --- | --- | --- |
| `banc` | 133 scénarios, 4 263 requêtes : réponses, bases, courriels, écritures du caster | non | oui (`banc`, 133 fichiers), **mais la référence ne suit plus cette copie** (voir plus bas) | tâche « Banc », chaque jour si `main` a changé ; en échec |
| `banc-rust`, `banc-temoin` | les deux hubs pas à pas et contrôle des masques | oui | — (ce sont les outils du gel) | à la main |
| `verif-hub-complet` | pile C complète avec le vrai caster | non | oui (`verif-hub-complet`) | à la main ; en échec, voir plus bas. `verif-hub-complet-c` (sans relevé du Rust) passe chaque dimanche |
| `verif-integration-c` et `contre-integration-c` | 31 scénarios et quatre contre-épreuves, une par groupe | non | résultats attendus de `verif_essais.py` | tâche « suite » |
| `valgrind-ppp` et `valgrind-ginan` | essais du C sous Valgrind | non | assertions du C | tâche « relevés » |
| 12 autres cibles `valgrind-*` avec enregistrement | programmes C sous Valgrind contre les relevés GNSS et les exemples | non | `oracle-effets` et `oracle-gnss` | tâche « relevés » |
| `compare` (9 outils : jetons, MFA, courriel, JSON, caster, rovers, mises à jour, rapports, surveillance) | au bit près contre `oracle/` | oui | non | à la main |
| `compare-qc`, `compare-qc-service` | contrôle qualité | oui | non | à la main |
| `compare-transform` | relais transformateur | oui | **oui : `compare-transform-fige`** (même nombre de cas) | à la main ; le figé dans `make check` |
| `compare-transform-service` | relais en service | oui | non | à la main |
| `compare-gnss` | calculs GNSS (RINEX, PPK, gzip…) | oui | **oui : `compare-gnss-fige`** (même nombre de cas) | à la main ; le figé dans `make check` |
| `compare-ppp`, `-rtk`, `-ssr`, `-survey`, `-ginan`, `-ginan-sync`, `-gnss-sim*`, `-sim-*`, `-exemples`, `-diag`, `-ppp-live`, `-gnss-ppp`, `-caster-factice` | grands nombres de cas contre l'oracle GNSS | oui | en partie : un échantillon réduit est figé dans la cible `valgrind-…` correspondante | à la main |
| `compare-mcp`, `compare-host`, `compare-frontal-service` | services en marche, côte à côte | oui | non | à la main |
| `compare-markdown`, `compare-tls`, `compare-frontal` | rendu Markdown, certificats, frontal | oui, mais leurs oracles (`oracle-markdown`, `oracle-tls`, `oracle-frontal`) **ne dépendent pas de `crates/hub`** | sans objet : ils survivent au retrait | à la main |

Aucune de ces cibles ne tourne dans la tâche « Hub C contre hub Rust » : les retirer ou les figer
ne fait gagner aucune minute de CI. L'enjeu est de **ne pas perdre de preuve** au retrait de
`crates/hub` : les oracles `oracle`, `oracle-qc`, `oracle-transform` et `oracle-gnss` dépendent de
`crates/hub` et ne se construiront plus. Construire l'un d'eux demande ici 13 min 42 s
(`oracle-transform`, à froid, 3 cœurs) et environ 1 Go de disque.

### Ce que les cibles `valgrind-*` ramènent au relevé, et l'écart voulu

Les relevés datent d'avant le changement de nom du logiciel et ne sont pas modifiés. Au rejeu, les pilotes
ramènent à l'ancien nom des champs précis, au texte exact : en-têtes RINEX et SP3, nom du client NTRIP, nom du
récepteur simulé, première ligne et étiquette des stations des fichiers de Ginan. Les scénarios
des corrections SSR et de Ginan reprennent le point de montage proposé d'office à ce moment-là, et la
conversion RTCM (`valgrind-gnss-ppp`) tourne à la date du relevé, pour la semaine GPS. Tout le
reste est comparé au bit près (`tools/compare_gnss_sim.py`).

Un écart voulu, dans `valgrind-ssr` : quand une source SSR seule dans son groupe devient muette, le Rust
annonçait une « bascule dans le groupe » alors qu'aucune autre source ne pouvait la relayer ; le hub C
n'annonce rien. Seules cette alerte et sa notification sont retirées du côté Rust ; un groupe d'au moins
deux sources est comparé tel quel (`tools/compare_ssr.py`, `sans_bascule_solitaire`).
`make rust-fige-check`, dans `make check`, éprouve ces règles : un texte voisin n'est pas ramené.

Limite de `valgrind-ssr` : dans ses trois scénarios de service, aucune bascule entre deux sources n'est annoncée et aucun
octet de la correction combinée n'est publié (« octets publiés 0 » dans sa sortie). Une vraie bascule
est éprouvée par `make essai-alertes-sources`, dans `make check` ; les octets publiés ne le sont pas par cette
cible.

### Le banc figé ne suit plus cette copie

Le passage du 21/12/2026 de la tâche « Banc » (50843864761) rejoue les 133 scénarios : 4 223
requêtes identiques sur 4 264, mais **1 232 écarts**, presque tous hors des réponses : 1 040 lignes
de la table `_sqlx_migrations` (migrations ajoutées au C après le gel, et une migration dont
l'empreinte a changé à la publication), 46 lignes de `rover_devices`, 23 en-têtes du fichier
`source.auth` du caster, 47 en-têtes ou longueurs de lignes de courriels (l'ancien nom du hub,
encodé en base64 dans le `From:` figé, n'a pas été remplacé à la publication) et 76 autres (corps
de réponses : journal des demandes, fichiers RINEX, état du caster ; lignes de `ai_requests`). Rejoué ici sur le
scénario `courriel` (`make essai-reference-banc`) : le témoin (référence intacte, hub C du dépôt)
donne 22 écarts au lieu de 0. Les quatre contre-épreuves du même essai, elles, passent : référence
falsifiée refusée (8), écart vu (9), hub C changé (message des 429) vu (10), base du C changée vue
(11). Ce n'est pas une dépendance au Rust ; c'est une référence figée à remettre d'accord (écarts
voulus à déclarer dans `banc/ecarts_c.json`, ou regel depuis le Rust de cette copie) avant que
`make banc` puisse remplacer quoi que ce soit.

## Ce qui peut se figer, et ce qui ne le peut pas

Peut se figer (entrées déterministes, sortie attendue), avec les outils qui existent déjà
(`tools/oracle_fige.py` pour un oracle qui lit des lignes et répond, `tools/rust_fige.py` pour les
effets) :

- `compare-transform`, `compare-gnss` : **figés dans ce travail** (paragraphe suivant) ;
- `compare-qc` : graine fixe (`--graine`), mais il tire aussi des octets de `os.urandom` dans ses entrées : à remplacer par le générateur à graine
  avant de figer, sinon le rejeu ne retrouve pas ses lignes ;
- `compare` (outils de `oracle/`) : graines fixes, mais les jetons prennent l'heure réelle
  (`time.time()` dans `tools/compare.py`) : il faut une heure donnée (comme `MH_NOW` côté C) avant
  de figer ; les empreintes argon2 du Rust (sel aléatoire) se figent telles quelles, le C les
  vérifie ;
- les grands `compare-…` GNSS : même mécanisme que les `valgrind-…` déjà figés, avec plus de cas
  (prévoir la taille des fichiers : l'échantillon actuel pèse 0,5 Mo pour `oracle-effets` et 6 Mo
  pour `oracle-gnss`).

Ne peut pas se figer tel quel :

- **différentiel au hasard sans graine** (une partie de `compare-qc` aujourd'hui) : chaque passage
  tire d'autres entrées ; figé, il devient un jeu fixe de cas, ce qui est une autre preuve (plus
  faible pour la recherche de nouveaux cas, aussi forte pour la non-régression). Remplacement
  proposé : graine fixe figée, et le fuzz du C (`make fuzz`) pour la recherche de nouveaux cas ;
- **services en marche côte à côte** (`compare-mcp`, `compare-host`,
  `compare-frontal-service`, `compare-qc-service`, `compare-transform-service`) : ils dépendent de
  l'heure, des délais et de l'ordre des échanges réseau. Remplacement proposé : la méthode de
  `verif-hub-complet` (relevé masqué de la pile Rust, figé une fois, relu contre la pile C) ;
- **`banc-rust`, `banc-temoin`, `verif-*-rust`, les cibles `-figer`** : ce sont les outils du gel ;
  ils partent avec le Rust.

## Figés dans ce travail : `compare-transform` et `compare-gnss`

Outil : `tools/oracle_fige.py` (déjà employé pour `valgrind-ginan` et `valgrind-sim-scenarios`),
posé à la place de l'oracle par un petit lanceur que le Makefile écrit dans `build/`.

- **Enregistrement historique** (commandes retirées). La
  comparaison en direct tourne normalement ; chaque ligne envoyée à l'oracle Rust et sa réponse
  entière sont enregistrées, avec ce que l'oracle écrit dans les dossiers cités (fichiers RINEX,
  gzip, Hatanaka, PPK). Le `LISEZ-MOI` du jeu (commande, commit, date, sommes SHA-256) est écrit à la
  fin. Les lignes envoyées sont gardées par leur empreinte SHA-256 (`ORACLE_FIGE_EMPREINTES=1`) :
  elles se régénèrent à l'identique (graines fixes), et les garder en clair triplait la taille
  (59,6 Mo au lieu de 15,9 Mo pour `compare-transform`).
- **Rejouer** (sans le Rust) : `make compare-transform-fige`, `make compare-gnss-fige`, dans
  `make check`. Le C tourne pour de vrai sur les mêmes entrées ; le côté Rust est relu. Une ligne
  qui n'est pas celle de l'enregistrement, au même rang, arrête l'oracle figé (« absent »,
  code 97) ; un jeu dont une somme ne correspond plus l'arrête aussi (« abîmée », code 96) : jamais
  de réussite muette.
- **Rejouable** : `compare-transform-figer` lancé deux fois donne un fichier identique au bit près
  (SHA-256 `c241f4f8…`). Pour `compare-gnss`, l'oracle écrit l'heure de création dans l'en-tête des
  RINEX (ligne `PGM / RUN BY / DATE`, que la comparaison masque) : un regel donne donc un autre
  fichier, à comparaison égale.
- **Correctif de l'outil** : un mot hexadécimal qui porte « chemin : message » (fichier de grille
  absent) perdait ses espaces au rejeu ; il est maintenant gardé en un seul mot (`hxe:`), avec un
  cas de plus dans `make oracle-fige-check` (l'ancien code y échoue). Les enregistrements déjà figés
  n'ont aucun mot de ce genre : ils se relisent comme avant.
- **Entrées indépendantes de la version de Python** : l'oracle figé reconnaît un fichier d'entrée
  par l'empreinte SHA-256 de ses octets. Les fichiers gzip abîmés de `compare-gnss`
  (`archive/BAD/…`, tronqué, CRC faux…) étaient tirés de `gzip.compress(…, mtime=0)`, qui n'écrit
  pas le même octet « système » dans l'en-tête selon Python : 3 jusqu'à 3.12 (Python d'Ubuntu
  24.04, celui de la CI), 255 depuis 3.13 (celui de l'enregistrement). Sur la CI, le premier
  fichier lu (`08.rtcm3.gz`) n'était donc pas celui de l'enregistrement, et la comparaison
  s'arrêtait (« absent », ligne 63) : échec franc, pas de réussite muette. Correctif : ces membres
  gzip sont écrits par `gz_fixe` (`tools/compare_gnss.py`) : en-tête fixé ici (heure 0, XFL 2,
  système 255), flux deflate de zlib au niveau 9, CRC et taille, soit exactement les octets de
  Python 3.13. L'empreinte reste celle des octets bruts (une empreinte du contenu décompressé ne
  dirait rien des fichiers abîmés, qui sont justement là pour leurs octets) : la comparaison reste
  exacte, **aucune clé enregistrée ne change** et rien n'est à réenregistrer. Vérifié : les
  33 fichiers d'entrée de `compare-gnss` sont identiques au bit près avec Python 3.11, 3.12, 3.13
  (zlib 1.3) et 3.14 (zlib 1.3.2 embarqué), et sous une autre date système (libfaketime,
  2019 et 2031) ; `make compare-gnss-fige` passe avec Python 3.11, 3.12 et 3.13 (45 380 cas,
  0 écart). `make oracle-fige-check` y gagne un cas (8) : octets de `gz_fixe` avec chaque Python 3
  du système (l'ancien code y échoue avec 3.11 et 3.12). Les fichiers texte écrits pour les deux
  comparaisons et les échanges avec l'oracle sont maintenant en UTF-8 explicite (avant : encodage
  de la machine, UTF-8 partout ici et sur la CI). `compare-transform` n'écrit aucun fichier
  compressé : ses entrées (texte, graines fixes) ne dépendent ni de Python ni de zlib. Reste une
  limite connue : une autre mise en œuvre de deflate que zlib (zlib-ng, par exemple) donnerait
  d'autres octets, donc un arrêt franc « absent » ; les archives de `mh-gnss archive` (zlib du
  système, `gzopen`) sont dans le même cas.

Nombre de cas, avant et après :

| Comparaison | En direct avec le Rust | Figée | Temps en direct ici | Temps figé ici |
| --- | ---: | ---: | ---: | ---: |
| `compare-transform` | 40 000 tirés + 7 fixes + 3 SSR, 0 écart | les mêmes 40 010 échanges, 0 écart | 3 min 19 s | 1 min 53 s |
| `compare-gnss` | 45 380 (rinex 62, lire 25, gga 20 003, ppk 16, moteur 25 102, textes 6, produits 166), 0 écart | les mêmes 45 380, 0 écart | 1 min 50 s | 1 min 40 s |

Essais de mutation (puis remis en place, 0 écart de nouveau) :

| Changement | Résultat |
| --- | --- |
| `src/transform.c` : heure des transformations décalée d'un jour | `compare-transform-fige` : **139 écarts**, échec |
| `src/transform.c` : message « projection inconnue » changé | 0 écart : ce message n'est jamais produit par les 40 010 échanges, ni en direct ni figé (le Rust ne le rend dans aucune réponse enregistrée) ; c'est une limite du tirage des cas, pas du gel |
| `src/rover_gga.c` : longueur maximale d'une phrase GGA 120 → 100 | `compare-gnss-fige` : **534 écarts** (gga 19 469 / 20 003), échec |
| un octet ajouté au fichier figé de `compare-transform` | oracle figé arrêté (jeu abîmé), échec |
| `TR_CAS=40001` (un cas de plus que l'enregistrement) | oracle figé arrêté (« absent »), échec |

Taille ajoutée au dépôt : 27,2 Mo (15,9 + 11,3, déjà compressés ; xz ne gagne que 12 à 30 %).
C'est à décider : on peut garder ces jeux, ou réduire le nombre de cas figés (ce serait une
preuve plus faible que la comparaison en direct, à dire comme telle).

## Ce qui n'a pas été figé ici, et pourquoi

Les autres comparaisons de la liste ci-dessus n'ont pas de jeu figé. Rien n'a été remplacé par du
vide : elles restent telles quelles, en direct avec le Rust tant qu'il est là. Raisons : le temps
de ce travail (chaque oracle se construit en plus de 10 min ici) et la place disque, très juste
au début de ce travail (moins de 1,2 Go libre) ; pour `compare` et `compare-qc`, un petit
changement des outils de comparaison est d'abord nécessaire (heure donnée, octets tirés avec la
graine).

## À faire avant la PR qui retire `crates/hub`

1. **Vérifier le contrat C.** `make verif-integration-c` exécute les 31 scénarios
   sans relevé externe. Chaque appel à `e.v` compte, y compris les répétitions.
   `make contre-integration-c` exige que le pilote détecte une attente volontairement
   fausse par groupe. [Correspondance des contrôles](integration-c.md).
   Les assertions qui nécessitent le client Station restent à vérifier sur ce client
   avant de retirer leurs essais.
2. **Remettre le banc figé d'accord avec cette copie** (paragraphe « Le banc figé ne suit plus
   cette copie ») : témoin de `make essai-reference-banc` à 0 écart, tâche « Banc » verte.
3. **Garder les preuves publiées.** Les jeux publiés et leur rejeu restent intacts.
   Les contrôles `valgrind-ppp` et `valgrind-ginan` exécutent les programmes C
   sous Valgrind avec leurs assertions. Aucun nouvel enregistrement Rust à produire.
   Pour les contre-épreuves, `make essai-reference-pile` lance le cas 5,
   `make essai-reference-pages` le cas 6 et `make essai-reference-banc` les cas
   7 à 11. Les cas 7 à 10 reprennent respectivement le mécanisme des cas 1 à 4.
4. **Données déplacées.** Les migrations et les fichiers servis sont dans
   `c/rtkc-hub/migrations` et `c/rtkc-hub/static`. Les variables `HUB_MIGRATIONS` et
   `HUB_STATIC` permettent de désigner une autre copie pour les essais. Le contrôle
   `scripts/migrations-figees.py` accepte aussi une référence Git antérieure au déplacement.
   `make essai-migrations-deplacees` vérifie la reprise d’une base et ses empreintes.
5. Les générateurs remplacés ont été retirés. Les contrôles croisés restants sont
   conservés jusqu’à validation de leur remplacement, comme indiqué en tête du document.

## Changement de la CI

**Étape 2 (fait)** : la tâche « Hub C contre hub Rust » ne construit plus le hub Rust.

Dans la tâche « Hub C contre hub Rust » de `.github/workflows/c23-preuves.yml` : on a retiré les
étapes `dtolnay/rust-toolchain`, `Swatinem/rust-cache` et « Hub Rust (référence) », `EXIGER_RUST=1`
de `make check`, et `RUST="$PWD/target/debug/backoffice"` de `make verif-csp`. Gain mesuré : 41 à
47 s par passage (environ 1,4 %), dont il faut retrancher le temps des deux comparaisons figées
ajoutées à `make check` si on les y garde (1 min 53 s et 1 min 40 s ici, en série).
`make sans-rust-check`, dans `make check`, garantit qu'aucune étape n'avait besoin du Rust. Les essais `crates/hub/**` du déclencheur `paths` restent tant que
`crates/hub` existe.

**Chaînes complètes** : plus aucun programme Rust dans cette tâche, et plus de série
« Comparaisons au Rust » . Une seule pile tourne, tout en C, jugée par ses propres
contrôles ; chaque banc part même quand un autre a échoué. Durées mesurées sur une machine de 4 cœurs,
constructions non comprises :

| Banc | Ce qu'il joue | Contrôles | Temps |
| --- | --- | ---: | ---: |
| `verif-station-autonome-c` | la Station sans hub, deux passages comparés entre eux | 149 | 1 min 52 s |
| `verif-station-chaine-c` | la Station et le rover avec le hub : appairage, corrections, mise à jour, coupures | 83 à 87 selon la Station | 8 min 40 s |
| `verif-chaine-corrections-c` | quatre récepteurs simulés, Station, station virtuelle, rover, base la plus proche | 22 | 2 min 25 s |
| `verif-hub-complet-c` | le hub complet avec le vrai caster : contrats, relais, serveur MCP, arrêts | non comptés | 2 min 20 s |

Le calcul de la station virtuelle a son propre essai en C, joué à chaque PR sortie du brouillon par la tâche
« rapides » (`c_port/vrs/tests/c_materiel.c`, programme `test_vrs --c-seul`) : position servie, code et phase comparés à
ceux d'un récepteur simulé au même endroit (2 mm au plus), et une époque entière comparée à ses valeurs enregistrées.
Non vu par ces bancs : les fuites de mémoire du rover et de `gnss-vrs`, qui s'arrêtent sur SIGTERM sans finir leur
programme ; `gnss-vrs` y est de plus construit sans ASan.

Ne sont plus comparés : les octets, réponses, tables et journaux d'une pile avec ceux d'une pile Rust. Les relevés
restent écrits (`build/verif-*/releve-c.json`), pour lire deux passages l'un contre l'autre. `verif-hub-complet`
garde sa comparaison au hub Rust figé, à lancer à la main : ses 47 écarts sont ceux du hub, à traiter avec la
référence du banc (« À faire », point 2).

L'état de l'horloge est donné à la Station par le banc (`ST_HORLOGE_ETAT`, prévu par elle pour ses
essais) : le résultat ne dépend plus du serveur de temps de la machine, et le cas « heure pas sûre »
a ses propres contrôles.

**La vraie Station C** n'est plus dans ce dépôt : `scripts/station-c23.sh` la construit depuis le
dépôt public `rtkc-station`, à une version figée (`STATION_REV`, à relever quand une nouvelle version
de la Station sort). `essai-appairage-station` et `verif-station-chaine-c` jouent la version 1.0.0-rc.2
et la version en préparation. Celle-ci refuse une adresse `http://` (`422 hub_address_invalid`) : il lui faut
l'adresse et le port du service HTTPS des Stations. Elle ne montre plus de code à recopier : l'opérateur accepte
d'un clic et la Station suit sa demande seule. Chaque banc reconnaît la démarche à la réponse de la Station
(`make essai-appairage-attente` et `make essai-roles-station`, dans `make check`). Pour essayer une autre
version : `STATION_REV=<commit complet>`. `make -C c/rtkc-hub essai-appairage-station` rejoue avec elle l'appairage et
la première diffusion ; une tâche à part de `c23-preuves.yml` le fait chaque semaine, sans programme Rust.
`make essai-cibles-flux` (dans `make check`, et dans `tiers.yml` à chaque PR qui touche un flux, un script
ou un Makefile) vérifie que chaque cible demandée par un flux existe, et que chaque banc des chaînes part sans attendre
le succès des autres.

## Étapes passées (ce à quoi renvoient les commentaires du dépôt)

Repris des fichiers du dépôt (Makefile, outils, `instantane-parite.md`) :

- **Étape 1** : le hub C se construit et s'essaie sans `crates/hub` ; sans lui, les comparaisons
  au Rust disent « SAUTÉ » ou échouent clairement, `EXIGER_RUST=1` les rend obligatoires
  (`tools/essai_sans_rust.sh`, `make essai-sans-rust`). Dernier état comparé :
  `instantane-parite.md`.
- **Étape 2** : l'image du hub ne contient plus de Rust (`deploy/docker/hub.Dockerfile`).
- **Étape 3** : ce qui tient encore l'ancienne interface (`make ancienne-interface`).
- **Étape 4** : résultats du Rust figés dans `tests/reference-rust` ; `verif-integration`, `verif-csp`,
  `verif-hub-complet` relisent la référence. Second essai : 25 écarts, rien de figé ; troisième
  essai : 0 écart, figé (détail dans `instantane-parite.md`). Migrations prévues dans
  `c/rtkc-hub/migrations`.
- **Étape 5** : le banc rejoue la référence figée, hub C seul (`make banc`). **5 bis** : réponse
  du C gardée quand le caster ne se recharge pas (`banc/ecarts_c.json`).
- **Étape 6** : côté Rust figé avec ses effets (`tools/rust_fige.py`, `make oracle-effets-figer`). Depuis, 8 réponses de
  `valgrind-survey` sont celles du C (raison et liste : LISEZ-MOI du jeu `oracle-effets`).
- **Étape 7** : plus aucune ligne de `make valgrind` sautée : toutes rejouent le gel.
- **Étape 1 bis (ce document, 22/12/2026)** : inventaire, mesure, garde `sans-rust-check`,
  `compare-transform` et `compare-gnss` figés.
