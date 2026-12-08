# VBS RTK Community : registre de la salle blanche

Le propriétaire veut un service VBS (station virtuelle partagée par tuile) qui ne reprenne **rien**
du code de vbsd (`millipede-vbs-service`, licence BSD-3). Ce registre dit
ce que l'agent qui a écrit le mode tuiles de `gnss-vrs` (branche `travail/vbs-rtkc`, 19/11/2026)
a lu, ce qu'il n'a pas lu, et comment vbsd a été utilisé.

## Règle suivie

- **Jamais lus** : le source de vbsd (y compris les copies du disque de travail `vbsd-src`,
  `vbs-src`, `ffi-vbsd` et les arbres construits par le banc), les patchs `patches/vbsd/` (branche
  `origin/travail/vbs-backoffice-suite`) et `patches/vbsd-alternative/` (branche
  `origin/travail/vbs-alternative-moyenne-distance`), les descriptions du fonctionnement interne de
  vbsd : `docs/vbs.md`, `docs/travail/vbs-backoffice.md`, une note interne, et dans
  `docs/vbs/alternative-moyenne-distance.md` tout sauf les tableaux de résultats.
- **vbsd en boîte noire** : construit depuis GitHub au commit épinglé, lancé avec les options du
  banc, jugé seulement sur ses sorties (observations fabriquées, notées par le rover du banc).

Aucun fichier interdit n'a été ouvert par erreur.

## Ce qui a été lu

| Source | Ce qui a été lu | Pourquoi |
|---|---|---|
| `AGENTS.md` | tout | règles du dépôt |
| `bench/vbs-alternative/README.md`, `banc.py`, `rover.py`, `realisme.py` (en-tête et options) | tout ou en partie | le banc de la PR #264 : nos scripts, autorisés |
| `docs/vbs/alternative-moyenne-distance.md` | les titres (`grep "^#"`) et les **lignes de tableaux** de la partie 4 (résultats), rien d'autre | chiffres de référence de #264 |
| `crates/gnss-vrs` (`lib.rs`, binaire, `service.rs`, `synthese.rs`, `champ.rs`, `geometrie.rs`, `temoin.rs`, `repetition/mod.rs`, `fabrique.rs`, `mobile.rs`, extraits de `reseau.rs`) | ce qu'il fallait pour s'y brancher | notre moteur (chaîne de C-4) |
| `crates/gnss-engine` (`netrtk.rs`, `bases.rs`, `baseline.rs`, `sim.rs`, `simnet.rs`, `models.rs`, `time.rs`, `products.rs`, `obs.rs`) | extraits | notre moteur |
| `crates/hub/src/bin/gnss_sim.rs` | en-tête (options de `network`) et un essai | simulateur |
| `crates/gnss-codec` (`station.rs`, `frame.rs`) | signatures | trames RTCM |
| branche `origin/travail/antenne-1033` : `docs/antenne/1033-et-calibration.md` (§ 0 à 1.5 et § 6), `crates/station-core/src/output.rs` (encodeur du 1008), `crates/gnss-codec/src/antenna.rs` (forme IGS sur 20 caractères) | extraits | convention de sortie demandée (`ADVNULLANTENNA`, hauteur 0, 1033 = 1008) |
| `bench/vrs/telecharger.py` | les adresses (`grep http`) | nouvel essai de joindre le RGP |
| Littérature publique | voir `docs/vbs/vbs-rtkc.md`, « Sources » | conception |

Fichiers dont seuls les **noms** ont été vus (liste de dossier, sans ouvrir le contenu) : les trois
patchs de `patches/vbsd/` (`git ls-tree`), le contenu du dossier de travail de #264 (`vbsalt`) et
son `outils.json` (des chemins de programmes).

## Comment vbsd a été construit et lancé

Recette du `README.md` du banc (commits de `deploy/docker/vbsd.Dockerfile`), dans un dossier de
travail à part, hors du dépôt :

- MRTKLIB `f4d5a02c2ed954f5f90d5ddb94b9ec4cac5fc12c`, vbsd `081071364d6a9316c9919f8f0cae96cf8ee5a2e7`
  (`git fetch --depth 1` depuis GitHub, `cmake`, `make tools/vbs_pipeline`) ;
- voie C : les trois patchs de `origin/travail/vbs-backoffice-suite` (commit `f5c0ed5d`) extraits par
  `git show … > fichier` puis appliqués par `git apply`, **sans être affichés** ;
- les journaux de compilation n'ont pas été lus (ils peuvent citer des lignes de source) ;
- lancement : `vbs_pipeline --mode emit … --vbs X,Y,Z --interval 1 --base …` avec la « recette
  servie » de `banc.py` (options en ligne de commande), sortie RINEX notée par notre rover.

## Ce que le mode tuiles doit à quoi

Le pavage hexagonal, l'hystérésis, l'admission, le partage du flux et le contrôle de pente sont
écrits à partir de notre moteur (`gnss-vrs`, `gnss-engine`) et de publications citées dans
`docs/vbs/vbs-rtkc.md`. Les seules informations venues de vbsd sont ses **résultats** sur le
banc (fixations, fausses fixations, précision), qui servent de point de comparaison.

## Travaux suivants

- État du moteur pour le hub (contrat 22, `crates/gnss-vrs/src/etat_service.rs`, branche `travail/etat-moteur-reseau`, 19/11/2026) : même règle respectée, aucun des fichiers « jamais lus » ci-dessus n'a été ouvert ; seuls notre moteur (`gnss-vrs`, `gnss-engine`) et le contrat 22 ont été lus.
