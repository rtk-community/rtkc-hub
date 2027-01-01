# Code d'autres projets

Inventaire du code repris d'autres projets (règle d'AGENTS.md, § 4 quater). Licences compatibles
avec l'AGPL-3.0 seulement ; la mention de copyright d'origine reste en tête de chaque fichier.
Chaque emprunt est provisoire : on le remplace par notre propre version dès qu'on sait faire.

| Fichier(s) | Origine (projet, adresse) | Version ou commit | Licence | À remplacer par |
|---|---|---|---|---|
| [`tiers/sqlite/`](tiers/sqlite/LISEZMOI.md) : `sqlite3.c`, `sqlite3.h` (amalgamation, non modifiée, **pas dans le dépôt**) | SQLite, https://sqlite.org (miroir https://github.com/sqlite/sqlite), prise de la crate `libsqlite3-sys` 0.39.1 (celle que compile rusqlite 0.41 « bundled » pour `espace-rover/releve`) | SQLite 3.54.1 | domaine public | rien tant que le GeoPackage de releve en a besoin : exception SQLite de `c_port/REGLES.md` § 2 bis (on ne réécrit pas SQLite) ; à suivre la version du `Cargo.lock` d'espace-rover |
| `tiers/` : **rien de leur code dans le dépôt** ; seulement la version épinglée et l'empreinte de chaque fichier (`tiers/rtklib-ex/`). Sources téléchargées et vérifiées hors dépôt par `tiers/tiers.sh recuperer rtklib-ex` (`tiers/sources/`, `.gitignore`) | RTKLIB-EX (demo5) de Tim Everett et T. Takasu, https://github.com/rtklibexplorer/RTKLIB | v2.5.1, commit `62d4677ed8425a4e2748c6d390b500d1afb493fc` | BSD-2-Clause (`license.txt` de la source, empreinte au manifeste) | rien : jamais liée à nos programmes ; oracle des essais (`tiers/LISEZMOI.md`) ; toute fonction adaptée dans notre code est inscrite ici à part |
| `tiers/` : même règle (`tiers/mrtklib/`, `tiers/tiers.sh recuperer mrtklib`) | MRTKLIB de H. Shiono et contributeurs, https://github.com/h-shiono/MRTKLIB | épinglée au commit que compile `vbsd` (tableau plus bas ; `tiers/tiers.sh verifier` refuse un écart) | BSD-2-Clause (`LICENSE` de la source, texte plus bas) | rien : même règle que RTKLIB-EX ; mise à jour par le bac à sable (`tiers/tiers.sh essayer`) |
| `crates/gnss-engine/src/lambda.rs` et son portage `c_port/engine/src/ge_lambda.c` (dans le hub) : fonctions `ltdl`, `gauss`, `perm`, `reduction` et `search` (résolution des ambiguïtés, méthode LAMBDA), **adaptées** de `LD`, `gauss`, `perm`, `reduction` et `search`. Relues côte à côte le 29/12/2026 : mêmes étapes, dans le même ordre ; les bornes de la recherche et les arrondis diffèrent. L'origine du reste du fichier (taux de réussite, fixation partielle, quantiles) n'a pas été examinée | RTKLIB, T. Takasu, https://github.com/tomojitakasu/RTKLIB (`src/lambda.c`) | version d'origine non notée à l'écriture ; comparé au `src/lambda.c` de RTKLIB-EX v2.5.1, SHA-256 `52555d2b64733869325d3dffd390bc0858b784c04bbf57a3d170138014a456e1` (en-tête « Copyright (C) 2007-2008 by T.TAKASU ») | BSD-2-Clause, lue dans `license.txt` ; texte plus bas | notre propre écriture, d'après de Jonge et Tiberius (1996) et Chang, Yang et Zhou (2005), prouvée contre celle-ci |
| `c/rtkc-hub/src/markdown.c` (dans le hub) : rendu Markdown, **porté fonction par fonction**, mêmes noms, sans les extensions que le hub n'emploie pas | crates `pulldown-cmark` et `pulldown-cmark-escape`, https://crates.io/crates/pulldown-cmark (Raph Levien, Google et contributeurs) | 0.12.2 ; 0.11.0 | MIT ; texte plus bas | notre propre lecteur, prouvé contre l'oracle par `tools/compare_markdown.py` |
| `c/rtkc-hub/src/qr.c` (dans le hub) : QR code en SVG, **porté** de `bits.rs`, `canvas.rs`, `ec.rs`, `optimize.rs`, `types.rs` et `render/svg.rs` ; les choix de la crate sont repris un à un | crate `qrcode` (kennytm), https://crates.io/crates/qrcode | 0.14.1 | MIT OR Apache-2.0, pris sous MIT ; texte plus bas | notre propre encodeur, écrit depuis la norme ISO/IEC 18004 |
| `c/rtkc-hub/src/gz.c` (dans le hub) : compresseur deflate, **porté** de `src/deflate/core.rs`, et en-tête gzip d'après flate2 | miniz_oxide, https://github.com/Frommi/miniz_oxide ; flate2, https://github.com/rust-lang/flate2-rs | le fichier dit miniz_oxide 0.9 et flate2 1.1 ; `Cargo.lock` : 0.9.1 et 1.1.11 | MIT OR Zlib OR Apache-2.0 ; MIT OR Apache-2.0 ; pris sous MIT, texte plus bas | zlib, déjà liée au hub, quand la sortie n'a plus à suivre celle du Rust octet pour octet |
| `c/rtkc-hub/src/chrono.c` (dans le hub) : lecture et écriture des dates, **adaptées** de `src/format/scan.rs`, `parse.rs`, `parsed.rs` et `formatting.rs` | chrono, https://github.com/chronotope/chrono | 0.4.45 | MIT OR Apache-2.0, pris sous MIT ; texte plus bas | notre propre lecteur de dates RFC 3339 |
| `c/rtkc-hub/src/mail.c` (dans le hub) : pliage des en-têtes du courriel (fonctions `ew_*`, `rfc2047`, `quoted_string`), **adapté** de email-encoding ; codage quoted-printable (`qp_*`), **adapté** de quoted_printable ; construction du message d'après lettre. L'envoi SMTP est à nous | email-encoding, https://github.com/lettre/email-encoding ; lettre, https://github.com/lettre/lettre ; quoted_printable, https://crates.io/crates/quoted_printable | 0.4.4, 0.11.26 ; 0.5.2 | MIT OR Apache-2.0 (email-encoding), MIT (lettre), pris sous MIT, texte plus bas ; 0BSD (quoted_printable, « Copyright (C) 2019 by Kartikaya Gupta », aucun avis exigé) | notre propre écriture, d'après les RFC 2045, 2047 et 5322 |
| `c_port/engine/src/cp_linalg.c` et `c_port/include/c_port/linalg.h` : calcul matriciel (produit, Cholesky, LU, SVD), **porté** pas à pas du Rust vers le C pour des résultats identiques | nalgebra, https://github.com/dimforge/nalgebra ; noyau du produit de matrices de matrixmultiply, https://github.com/bluss/matrixmultiply | nalgebra 0.33.3 ; matrixmultiply 0.3.11 | nalgebra : Apache-2.0 ([texte](c_port/engine/LICENSE-nalgebra.txt)) ; matrixmultiply : MIT OR Apache-2.0, pris sous MIT, texte plus bas | notre propre calcul matriciel, quand les résultats n'ont plus à suivre ceux du Rust au bit près |
| `c_port/engine/src/cp_rng.c` et `c_port/include/c_port/rng.h` (dans le hub, pour le simulateur) : générateur aléatoire reproductible, **porté** ; `c_port/engine/src/cp_zig_tables.h` : tables recopiées de `rand_distr` (`ziggurat_tables.rs`) | projet Rand, https://github.com/rust-random/rand (crates `rand`, `rand_chacha`, `rand_core`, `rand_distr`) | séries 0.8, 0.3, 0.6 et 0.4.3 ; `Cargo.lock` : 0.8.8, 0.3.1, 0.6.4 et 0.4.3 | MIT OR Apache-2.0, pris sous MIT ; texte plus bas | notre propre générateur, quand les scénarios simulés n'ont plus à suivre ceux du Rust |
| `c/rtkc-hub/src/qr_tables.h` (produit par `tools/qr_tables.py`) | crate `qrcode` (kennytm), https://crates.io/crates/qrcode : tables de la norme ISO/IEC 18004 relevées dans ses sources | 0.14.1 | MIT OR Apache-2.0 | tables recalculées depuis la norme |
| `c/rtkc-hub/src/md_tables.h` (produit par `tools/markdown_tables.py`) | crate `pulldown-cmark`, https://crates.io/crates/pulldown-cmark (`src/entities.rs`, `src/puncttable.rs`) ; repliement de casse de la crate `unicase` | 0.12.2 ; 2.10.0 | MIT ; MIT OR Apache-2.0 | tables tirées des données HTML5 et Unicode |
| `c_port/src/gc_rtcm_tables.h` (produit par `c_port/tools/rtcm_rs_tables.py`) | crate `rtcm-rs`, https://crates.io/crates/rtcm-rs : champs et longueurs des messages relevés dans ses sources | 0.11.0 | MIT OR Apache-2.0 | tables tirées de la norme RTCM 10403 |
| Fichier des antennes de l'IGS `igs20.atx` : **ni dans le dépôt, ni dans l'export, ni dans le programme** (l'ancien extrait `antennes-igs.js` est retiré). La Station C le télécharge chez l'utilisateur, seulement s'il l'allume (éteint par défaut), depuis l'adresse réglée ; lu par `c_port/station-antennes/` (code du projet, dans le dépôt de la Station, `rtkc-station`) | IGS, https://files.igs.org/pub/station/general/igs20.atx (adresse par défaut, réglable) : noms des antennes de récepteur et décalage G01 du centre de phase | la dernière publiée au moment du téléchargement (édition, par exemple `igs20_2447`, et SHA-256 affichées dans les réglages de la Station) | données publiques de l'IGS, **non redistribuées**. Réponse de l'IGS du 11/12/2026, par son comité des produits d'antennes : `igs20.atx` est utilisable, dans sa version actuelle ou une version antérieure, avec le logiciel libre ; l'IGS souhaite que chacun ait la dernière version et suggère de la télécharger sur son site. L'IGS est citée comme source dans la page de réglages. Citation recommandée par l'IGS : Johnston, G., Riddell, A., Hausler, G. (2017), « The International GNSS Service », *Springer Handbook of Global Navigation Satellite Systems*, pp. 967–982, Springer, https://doi.org/10.1007/978-3-319-42928-1_33. | rien : rien n'est copié |
| `crates/hub/static/vendor/echarts/echarts.min.js`, posé par [`tiers/echarts/`](tiers/echarts/LISEZMOI.md), pas dans le dépôt (fichier minifié officiel du paquet npm `echarts`, non modifié ; licences à côté : `LICENSE`, `NOTICE`, `LICENSE-d3`, `LICENSE-zrender`) | Apache ECharts, https://github.com/apache/echarts, https://echarts.apache.org (paquet https://registry.npmjs.org/echarts/-/echarts-6.1.0.tgz, publié le 19/05/2026 ; comprend ZRender 6.1.0 et des morceaux de d3) | 6.1.0 ; empreinte npm `sha512-q0yaFPgg…pIyHZA==` vérifiée ; SHA-256 du fichier `b66b25ae…0d0fd0` (empreinte SRI dans `index.html`) | Apache-2.0 (ECharts) ; BSD-3-Clause (ZRender, d3) ; 0BSD (tslib) | rien tant que la carte de couverture VBS s'en sert (bibliothèque, pas de code recopié) ; suivie par la veille (`scripts/veille-outils.toml`) |
| `crates/hub/static/vendor/maplibre/`, posé par [`tiers/maplibre/`](tiers/maplibre/LISEZMOI.md), pas dans le dépôt : `maplibre-gl.mjs`, `maplibre-gl-worker.mjs`, `maplibre-gl.css` (fichiers du paquet npm `maplibre-gl`, non modifiés ; licence `LICENSE.txt` à côté) ; servis à `/vendor/maplibre/` par le hub C | MapLibre GL JS, https://github.com/maplibre/maplibre-gl-js, https://maplibre.org (paquet https://registry.npmjs.org/maplibre-gl/-/maplibre-gl-6.23.1.tgz) | 6.23.1 ; empreinte npm `sha512-9vAWeyIu…lkMm9Q==` vérifiée ; SHA-256 de `maplibre-gl.mjs` `f99eb3be…ee2b2f5` | BSD-3-Clause (MapLibre, et Mapbox GL JS dont il est issu) | rien tant que le fond de carte OpenFreeMap de Vigie s'en sert (réglage éteint par défaut ; bibliothèque, pas de code recopié) ; suivie par la veille (`scripts/veille-outils.toml`). Les données du fond (tuiles, style, polices, pictogrammes d'OpenFreeMap, données © OpenStreetMap sous ODbL) ne sont **jamais** dans le dépôt : le hub les lit à la demande et les garde dans son cache, attribution affichée sur la carte |
| `crates/hub/static/geo/` (fonds de carte en GeoJSON simplifié, dont `monde.json` pour proposer le pays des bases, produits par `tools/fonds_carte.sh` ; sources, dates et licences dans `geo/SOURCES.md` et `geo/index.json`) | Natural Earth, https://www.naturalearthdata.com (`ne_50m_admin_0_countries`, `ne_10m_admin_1_states_provinces`) ; IGN, ADMIN EXPRESS COG CARTO, https://geoservices.ign.fr/adminexpress (régions et départements de la France) | Natural Earth 5.1.1 ; ADMIN EXPRESS COG CARTO 4.0, édition du 01/01/2026 | [domaine public](https://www.naturalearthdata.com/about/terms-of-use/) (Natural Earth) ; Licence Ouverte 2.0 d'Etalab, attribution « IGN, ADMIN EXPRESS » affichée sous la carte | rien : données de référence, à refaire avec le script à chaque nouvelle édition |
| `crates/hub/static/geo/mers.json` (noms des mers en français et en anglais, géométrie simplifiée à 0,05° (environ 5 km) et arrondie au millième, champs inutiles retirés ; produit par `c/rtkc-hub/tools/fond_mers.py`, qui vérifie l'empreinte de l'entrée ; inscrit à `geo/index.json`) | Natural Earth, https://www.naturalearthdata.com, couche `ne_10m_geography_marine_polys.geojson` du dépôt https://github.com/nvkelso/natural-earth-vector, étiquette `v5.1.2` | 5.1.2 ; SHA-256 de l'entrée `53f865e8ffa966cdd402145c82c5cd14ee7ce974cd0eb9a3f59f03a4cfd2d66c` (306 entités, 289 gardées, fichier servi de 379 836 octets) | domaine public (`LICENSE.md` du dépôt Natural Earth) | donnée, à garder ou remplacer (à refaire avec l'outil à chaque nouvelle édition) |
| `crates/charte/polices/BricolageGrotesque-variable.ttf` (fichier d'origine non modifié, le même que `c_port/vigie/polices/BricolageGrotesque-variable.ttf`, SHA-256 `413e7357…2ac682`) et sa licence `OFL-BricolageGrotesque.txt` ; servis à `/polices/` par le hub C et la Station C, embarqués dans la Station C par `c_port/station-reseau/gen_ui.py` (dépôt `rtkc-station`) | Bricolage Grotesque (Mathieu Triay, https://github.com/ateliertriay/bricolage), copiée depuis Google Fonts, https://github.com/google/fonts (`ofl/bricolagegrotesque/BricolageGrotesque[opsz,wdth,wght].ttf`) | branche `main` du 06/12/2026 | SIL Open Font License 1.1 (licence servie avec la police) | rien : police de caractères, pas du code ; un sous-ensemble WOFF2 plus léger demanderait un outil absent de la machine (fontTools), et une version modifiée devrait vérifier les noms réservés de l'OFL |
| `c/rtkc-hub/tests/donnees/srtm/N31W008_toubkal_r3368_c290_32x32.bin` (extrait de 2 048 octets d'une tuile du relief, pour les essais seulement ; origine et empreintes dans `LISEZMOI.md` du dossier). Les tuiles complètes ne sont **jamais** dans le dépôt : l'administrateur les installe avec `deploy/srtm/installer-tuiles.py` (voir `docs/hub-c/srtm.md`) | SRTM (NASA/NGA, distribuée par l'USGS), par le jeu public Terrain Tiles d'AWS (Mapzen), https://elevation-tiles-prod.s3.amazonaws.com/skadi/N31/N31W008.hgt.gz | tuile du 26/04/2016, ETag `ee5e88c2…dd9f1-2`, SHA-256 de l'extrait `3657cf68…dda959` | domaine public (« SRTM data courtesy of the U.S. Geological Survey ») | rien : donnée d'essai |
| `c/rtkc-hub/tests/donnees/altimetrie/fr_ign_RAF20_paris.tif`, `.gtx` (extrait de 18 × 20 nœuds autour de Paris, pour les essais seulement ; origine et empreintes dans `LISEZMOI.md` du dossier). Les grilles complètes ne sont **jamais** dans le dépôt : l'administrateur les installe avec `deploy/altimetrie/installer-grilles.py` (voir `docs/hub-c/altimetrie.md`) | IGN, grille de conversion altimétrique RAF20, dans PROJ-data, https://github.com/OSGeo/PROJ-data (`fr_ign/fr_ign_RAF20.tif`) | PROJ-data 1.25.0, SHA-256 de la grille `dc0cc2a3…f25605` | Licence Ouverte Etalab 2.0 (crédit : « IGN – grille RAF20 ») | rien : donnée d'essai |
| `c/rtkc-hub/src/mouvement.c` (table `mh_mv_plaques` : 11 pôles d'Euler du modèle ITRF2014-PMM, 33 nombres ; le modèle adopté n'a pas de biais de vitesse de l'origine ; aucun code repris) | Altamimi, Z., Métivier, L., Rebischung, P., Rouby, H., Collilieux, X. (2017), « ITRF2014 plate motion model », *Geophysical Journal International* 209(3), pp. 1906–1912, https://doi.org/10.1093/gji/ggx136 | tableau 1 de l'article (valeurs publiées, saisies dans le code ; relues contre l'article le 16/12/2026, voir `docs/hub-c/mouvement-bases-protocole.md` § 3.2) | valeurs scientifiques publiées, citées | rien : valeurs de référence |
| `c/rtkc-hub/tests/donnees/altimetrie/us_nga_egm08_25_paris.tif`, `.gtx`, `us_nga_egm96_15_paris.tif`, `.gtx` (extraits de 12 × 14 et 6 × 8 nœuds autour de Paris, pour les essais seulement) | NGA (États-Unis), modèles EGM2008 et EGM96, dans PROJ-data (`us_nga/us_nga_egm08_25.tif`, `us_nga/us_nga_egm96_15.tif`) | PROJ-data 1.25.0, SHA-256 `4191d471…bef17a` et `db493027…e0b78d` | domaine public | rien : donnée d'essai |
| Grilles et dalles d'altitude **installées par l'administrateur** sous `MH_ALTI_DIR` (jamais dans le dépôt ni dans les images) par `deploy/altimetrie/installer-grilles.py`, qui écrit leur `SOURCES.txt` ; crédits affichés par le back-office (carte « Modèles d'altitude ») | géoïdes : IGN (RAF20, RAC23, RAF18b, RAGTBT2016, RAMART2016, RAR07, GGGUY15, GGM23v2, RASPM2018) et NGA (EGM2008, EGM96), par PROJ-data ; relief : IGN RGE ALTI et BD ALTI (Géoplateforme) ; Copernicus DEM GLO-30 et GLO-90 (jeu public d'AWS Open Data) | PROJ-data 1.25.0 (taille et SHA-256 de chaque grille dans le script) ; dalles Copernicus vérifiées par leur ETag | IGN : Licence Ouverte Etalab 2.0 ; NGA : domaine public ; Copernicus DEM : licence d'accès libre et gratuit de l'Union européenne et de l'ESA, avec la mention « produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS by the European Union and ESA; all rights reserved » (texte exact de la licence **non relu** : le site de l'ESA n'était pas joignable depuis l'environnement de travail ; à vérifier par le propriétaire) | rien : données installées à part, jamais redistribuées par le dépôt |
| `c_port/vigie/polices/` : les mêmes cinq polices et leurs licences `OFL-*.txt`, fichiers d'origine non modifiés (empreintes dans `c_port/vigie/polices/README.md`) ; intégrées au hub C par `c_port/vigie/embarquer.c` et servies à `/vigie/polices/` (interface Vigie) | Bricolage Grotesque (Mathieu Triay) et IBM Plex (IBM), copiés depuis Google Fonts, https://github.com/google/fonts | branche `main` du 06/12/2026 | SIL Open Font License 1.1 (nom réservé « Plex ») | rien : polices de caractères, pas du code |
| `crates/station-core/src/firmware_unicore.rs` : protocole du chargeur série des récepteurs Unicore UM980/UM982 (séquence d'entrée, XMODEM-1K et sa somme de contrôle), **réécrit en Rust** (aucune ligne de C copiée) ; mention de droits et texte BSD-3 complets en tête du fichier | Decipede, https://github.com/philippebourcier/decipede (`src/um980_fw.c`) | commit non noté à l'écriture ; dernier commit connu de la veille : `56a8b808` (8 octobre 2026), à confirmer | BSD-3-Clause (« Copyright (c) 2026, the decipede authors ») | protocole décrit par Unicore, ou relevé sur un UM980 de banc |
| `c/rtkc-hub/src/toml_de.c` (lecteur TOML : analyse, première erreur et son rendu, conversion des nombres et des dates ; mention de droits et texte MIT en tête du fichier) et `src/toml_de.h` | toml-rs, https://github.com/toml-rs/toml : crates `toml_parser`, `toml`, `toml_datetime` (logique du lexer, du parseur et des messages adaptée en C23, pour que `gnss-sim flotte` lise ses fichiers TOML et en écrive les erreurs au bit près comme le Rust) | toml 1.2.3, toml_parser 1.1.7, toml_datetime 1.1.3 (celles du `Cargo.lock`) | MIT OR Apache-2.0 (« Copyright (c) Individual contributors ») | notre propre lecteur TOML, prouvé contre l'oracle par `make compare-sim-flotte` |
| `crates/hub/static/vendor/leaflet/`, posé par [`tiers/leaflet/`](tiers/leaflet/LISEZMOI.md), pas dans le dépôt : `leaflet.js`, `leaflet.css`, `images/` (fichiers du paquet publié, licence `LICENSE` à côté) | Leaflet, https://github.com/Leaflet/Leaflet, https://leafletjs.com | 1.9.4 | BSD-2-Clause | rien de prévu (carte du back-office) |
| `c_port/station-majour/tests/g_mz_deflate.c`, `g_mz_deflate.h` (dans le dépôt de la Station, `rtkc-station`, pas ici ; compresseur deflate, **essais seulement**, jamais lié à la Station : refait au bit près les archives `.tar.gz` du générateur C de l'oracle des mises à jour ; mentions de droits et texte MIT en tête du fichier) | miniz_oxide, https://github.com/Frommi/miniz_oxide (`src/deflate/core.rs`, `stored.rs`, `stream.rs`, traduits ligne à ligne en C23) ; conduite d'appel de flate2, https://github.com/rust-lang/flate2-rs (`src/zio.rs`) | miniz_oxide 0.9.1, flate2 1.1.11 (celles du `Cargo.lock`) | MIT OR Zlib OR Apache-2.0 (miniz_oxide), MIT OR Apache-2.0 (flate2), pris sous MIT | à remplacer par notre propre compresseur deflate de mêmes décisions, ou à retirer quand les entrées de l'oracle des mises à jour n'ont plus à suivre celles du Rust |


Les trois fichiers de tables (`qr_tables.h`, `md_tables.h`, `gc_rtcm_tables.h`) sont des **tables de données** produites par un script depuis les sources des
crates. Le C qui se sert des deux premières (`qr.c`, `markdown.c`) est lui aussi un emprunt, inscrit plus haut.

### Avis de licence MIT des emprunts (à conserver)

Relevés le 29/12/2026 dans le fichier de licence de chaque version citée. Le texte de l'autorisation est le
même partout ; seuls les titulaires des droits changent (pour chrono, le texte est aussi celui-ci, dans un
fichier qui réunit les deux licences au choix).

- pulldown-cmark et pulldown-cmark-escape : « Copyright 2015 Google Inc. All rights reserved. »
- qrcode : « Copyright (c) 2016 kennytm »
- miniz_oxide : « Copyright 2013-2014 RAD Game Tools and Valve Software », « Copyright 2010-2014 Rich
  Geldreich and Tenacious Software LLC », « Copyright (c) 2017 Frommi », « Copyright (c) 2017-2024 oyvindln »
- flate2 : « Copyright (c) 2014-2026 Alex Crichton »
- chrono : « Copyright (c) 2014--2026, Kang Seonghoon and contributors. »
- email-encoding : « Copyright (c) 2021-2026 Paolo Barbolini »
- lettre : « Copyright (c) 2014-2024 Alexis Mousset », « Copyright (c) 2019-2025 Paolo Barbolini »,
  « Copyright (c) 2018 K. »
- matrixmultiply : « Copyright (c) 2016 - 2023 Ulrik Sverdrup "bluss" », « Copyright (c) 2018 R. Janis
  Goldschmidt », « Copyright (c) 2021 DutchGhost »
- rand, rand_chacha, rand_core : « Copyright 2018 Developers of the Rand project », « Copyright (c) 2014 The
  Rust Project Developers » ; rand_distr : la première mention seulement
- rtcm-rs (tables) : « Copyright (c) 2023 martinhakansson »
- unicase (tables) : « Copyright (c) 2014-2026 Sean McArthur »

```text
Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### Avis de licence de RTKLIB (à conserver)

Texte exact du fichier `license.txt` de RTKLIB-EX v2.5.1 (SHA-256
`219747832d49ee958457b2934080ab8d94bd9d8e45fcb1c36f89776fd2c5ed8a`).

```text
The RTKLIB software package is distributed under the following BSD 2-clause
license. Users are permitted to develop, produce or sell their own non-
commercial or commercial products utilizing, linking or including RTKLIB as long
as they comply with the license.

--------------------------------------------------------------------------------

         Copyright (c) 2007-2020, T. Takasu, All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

Redistributions of source code must retain the above copyright notice, this list
of conditions and the following disclaimer. Redistributions in binary form must
reproduce the above copyright notice, this list of conditions and the following
disclaimer in the documentation and/or other materials provided with the
distribution.

The software package includes some companion executive binaries or shared
libraries necessary to execute APs on Windows. These licenses succeed to the
original ones of these software.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

--------------------------------------------------------------------------------

Notes:
Previous versions of RTKLIB until ver. 2.4.1 had been distributed under GPLv3
license.
```

### Emprunts possibles, à examiner

Ces fichiers **disent** suivre un autre projet. Aucune comparaison ligne à ligne n'a été faite : rien n'est
affirmé ici, et la liste n'est pas complète.

- `c/rtkc-hub/src/json.c` : écriture et lecture comme `serde_json`, nombres au format de `zmij`.
- `c/rtkc-hub/src/serde.c`, `serde_toml.c` : messages et règles de `serde_json`, `serde_path_to_error`, `toml`.
- `c/rtkc-hub/src/query.c` : lecture des paramètres comme `axum`.
- `c/rtkc-hub/src/archive.c` : lecture des fichiers compressés comme `flate2`.
- `c/rtkc-hub/src/auth.c` : règles des crates `password-hash`, `argon2` et `jsonwebtoken`.
- `c/rtkc-hub/src/http.c` : règles de `httparse` et `hyper`.
- `c/rtkc-hub/src/mcp_url.c` : adresses lues comme la crate `url`.
- `c/rtkc-hub/src/pem.c` : lecture comme les crates `pem` 4.0.0 et `base64` 0.23.1.
- `c/rtkc-hub/src/tls.c` : lecture des adresses IP, dite recopiée de `core::net::parser` (bibliothèque
  standard de Rust).
- `c_port/engine/src/ge_eph_rtcm.c` : éphémérides codées comme la crate `rtcm-rs` 0.11.
- `c_port/engine/src/ge_sbf.c`, `c_port/engine/src/ge_ubx.c` : disposition des trames Septentrio et u-blox
  « telle que RTKLIB la lit », disent `crates/gnss-engine/src/sbf.rs` et `ubx.rs`.

## Composants tiers compilés

Sources d'autres projets que nos fichiers de construction **récupèrent à la construction**
(par git, à un commit épinglé) pour les compiler. Leur code n'est **pas** dans ce dépôt et n'a pas
été recopié. Le contrôle `scripts/tiers_compiles.py` (flux `.github/workflows/tiers.yml`) échoue si
un composant récupéré dans un Dockerfile, un script, un Makefile ou un workflow n'est pas inscrit
ici, si un commit épinglé manque à sa ligne, ou si une ligne n'est plus employée. Les crates Rust
(`Cargo.lock`, `deny.toml`), les paquets apt, pip et npm et les actions GitHub ne sont pas couverts
par ce contrôle.

| Composant | Où il est récupéré et compilé | Origine | Version et commit | Licence | Avis à conserver |
|---|---|---|---|---|---|
| MRTKLIB, bibliothèque `libmrtklib.a` (cible CMake `mrtklib`), liée statiquement à `vbsd` | `tiers/vbsd/Dockerfile` (image du service `vbsd`, `docker-compose.yml`, profil `vbs-moteur`, construite à l'installation sauf `HUB_VBS=off`) | H. Shiono et le projet MRTKLIB, https://github.com/h-shiono/MRTKLIB | **v0.7.21**, commit `e71ec9f3f24af38b9817aa965d4efd93d9138c6a` (étiquette `v0.7.21`, correspondance relevée le 29/12/2026 sur le dépôt d'origine) | BSD-2-Clause pour MRTKLIB ; licence de tomlc99, rangé dans MRTKLIB (`src/core/tomlc99/`), **à relever** sur son fichier `LICENSE` | texte ci-dessous, conservé dans l'image sous `/usr/share/doc/vbsd/LICENSE.mrtklib` ; fichier `LICENSE` de tomlc99, copié par la recette sous `/usr/share/doc/vbsd/LICENSE.tomlc99` (la construction échoue s'il manque) |
| vbsd (millipede-vbs-service), programme `vbs-engine/tools/vbsd`, moteur du VBS | `tiers/vbsd/Dockerfile` (même image) | Philippe Bourcier, https://github.com/philippebourcier/millipede-vbs-service | commit `081071364d6a9316c9919f8f0cae96cf8ee5a2e7` (aucune étiquette relevée ; la veille suit la tête du dépôt) | BSD-3-Clause, relevée sur le fichier `LICENSE` du dépôt au commit épinglé (« BSD 3-Clause License », Copyright (c) 2026, Philippe Bourcier ; SHA-256 du fichier `99bdb138ebb1713a1958aae28c7a07615a5e601b9b528157741e8e63fe275bdc`) ; son texte n'est pas recopié ici | fichier `LICENSE` de la source, copié par la recette dans l'image sous `/usr/share/doc/vbsd/LICENSE` (la construction échoue s'il manque) |
| Ginan, programme `pea` (corrections SSR régionales, facultatif) | `tiers/ginan/Dockerfile` (image construite par l'utilisateur, surtout pour arm64). Sur x86_64, `docker-compose.yml` prend l'image officielle `gnssanalysis/ginan`, que nous ne construisons pas | Geoscience Australia, https://github.com/GeoscienceAustralia/ginan | **v4.1.4**, commit `5033996b279a4b128b70df9ecc6544cf0600248c` (étiquette `v4.1.4`, relevée le 29/12/2026 ; la construction refuse un autre commit) | Apache-2.0, lue dans `LICENSE.md` au commit épinglé (SHA-256 `6ccdcc2ecc3df2f6566e367818aeafeaad328b72f3bb668d291abf264abccab7`) ; composants d'autres projets dans ses sources : voir « À inventorier » | « Copyright 2020 Geoscience Australia » ; la recette ne copie pas encore ce fichier dans l'image finale : à ajouter |
| Pilote C++ de MongoDB, bibliothèques `mongocxx` et `bsoncxx`, liées à `pea` dans la même image | `tiers/ginan/Dockerfile` | MongoDB, https://github.com/mongodb/mongo-cxx-driver | **r3.10.1**, commit `feb0ae8a4f8d8ccab0ca7a80a5e95d39590911df` (étiquette `r3.10.1`, relevée le 29/12/2026 ; la construction refuse un autre commit) | Apache-2.0, lue dans `LICENSE` au commit épinglé (SHA-256 `cb5e8e7e5f4a3988e1063c142c60dc2df75605f4c46515e776e3aca6df976e14`) | `LICENSE` et `THIRD-PARTY-NOTICES` de la source : même remarque |

À nous, sous AGPL-3.0 : la recette, le lanceur du conteneur et l'installation du moteur, réunis dans `tiers/vbsd/` ; aucune source du moteur n'y est. La recette n'applique aucun correctif à `vbsd` ni à MRTKLIB. Les licences BSD à deux et à trois clauses permettent de distribuer un binaire avec un logiciel sous AGPL-3.0, à condition de garder leurs avis : l'image garde ceux de `vbsd` et de MRTKLIB.

MRTKLIB range dans ses sources un composant d'un autre projet, tomlc99 (`src/core/tomlc99/` : `toml.c`, `toml.h` et un fichier `LICENSE` propre, SHA-256 `65208711da5db7c659d3739062ea6ab9ab1322409e095fafa3b7de87d44ddcec` au manifeste `tiers/mrtklib/MANIFESTE.sha256`). L'avis de MRTKLIB recopié ci-dessous ne le cite pas. La recette garde ce fichier dans l'image sous `/usr/share/doc/vbsd/LICENSE.tomlc99`. Sa licence, relevée sur ce fichier (même SHA-256 que le manifeste), est la licence MIT (« MIT License », Copyright (c) CK Tan, https://github.com/cktan/tomlc99) ; son texte n'est pas recopié ici. Relevé le 29/12/2026 sur la v0.7.21 : la cible `mrtklib` compile bien `toml.c` dans `libmrtklib.a`, mais le programme `vbsd` n'en contient aucune fonction ; le fichier de licence reste gardé dans l'image.

Depuis la v0.7.21, MRTKLIB demande la bibliothèque zlib (Jean-loup Gailly et Mark Adler, licence zlib). La recette prend les paquets Debian `zlib1g-dev` et `zlib1g`, sans les modifier ; `vbsd` lui est lié dynamiquement, et l'avis de licence est celui du paquet (`/usr/share/doc/zlib1g/copyright`).

La recette et la version épinglée dans `tiers/mrtklib/ORIGINE` emploient la **même version** de MRTKLIB (v0.7.21 ; `tiers/tiers.sh verifier` refuse un écart avec `vbsd`). Le fichier `LICENSE` est identique aux commits de v0.7.19, de v0.7.20 et de v0.7.21 (SHA-256
`90ec2bfa1dc636d8656028e932c44933b8178cfd5b8963af3259fa9b989b7d19`).

### Avis de licence de MRTKLIB (à conserver)

Texte exact du fichier `LICENSE` de MRTKLIB aux commits `e71ec9f3f24af38b9817aa965d4efd93d9138c6a`,
`49b28df4a7d2019eadb3ba56ee4dd2750612a2f1`,
`84fca367d749946c5cf83b8fc8eda0e65e4e5827` et `f4d5a02c2ed954f5f90d5ddb94b9ec4cac5fc12c`. La licence demande de le garder avec la source et de
le reproduire avec tout binaire distribué (par exemple l'image `vbsd`).

```text
The MRTKLIB software package is distributed under the following BSD 2-clause
license. Users are permitted to develop, produce or sell their own non-
commercial or commercial products utilizing, linking or including MRTKLIB as long
as they comply with the license.

--------------------------------------------------------------------------------

         Copyright (c) 2026, H. Shiono (MRTKLIB Project). All rights reserved.
         Copyright (c) 2023-2025, Cabinet Office, Japan. All rights reserved.
         Copyright (c) 2024-2025, Lighthouse Technology & Consulting Co. Ltd. All rights reserved.
         Copyright (c) 2023-2025, Japan Aerospace Exploration Agency. All Rights Reserved.
         Copyright (C) 2023-2025, TOSHIBA ELECTRONIC TECHNOLOGIES CORPORATION. All Rights Reserved.
         Copyright (c) 2015-, Mitsubishi Electric Corp. All rights reserved.
         Copyright (c) 2014-, Geospatial Information Authority of Japan. All rights reserved.
         Copyright (c) 2014, T. Suzuki. All rights reserved.
         Copyright (c) 2013-, Tim Everett (rtklibexplorer). All rights reserved.
         Copyright (c) 2007-2023, T. Takasu. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

Redistributions of source code must retain the above copyright notice, this list
of conditions and the following disclaimer. Redistributions in binary form must
reproduce the above copyright notice, this list of conditions and the following
disclaimer in the documentation and/or other materials provided with the
distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

--------------------------------------------------------------------------------

Notes:
Previous versions of RTKLIB until ver. 2.4.1 had been distributed under GPLv3
license.
```

**Retiré** (15/12/2026) : `deploy/rtkbase-54/antenne/AS-ANT3BCAL01_NONE.atx`, bloc recopié de
`ngs20.atx` (NGS, https://geodesy.noaa.gov/ANTCAL/). Le site du NGS n'indique pas sous quelle licence
ses fichiers ANTEX peuvent être redistribués (pages ANTCAL, avertissement et politique ANTCAL lus ce
jour-là) : le fichier est sorti du dépôt (il reste dans l'historique), se télécharge à la source, et les essais lisent `tests/donnees/antenne-fictive.atx`,
fichier à nous aux valeurs inventées.

### Programmes publiés par d'autres, lancés à côté du hub sans être modifiés

Leur code n'est ni dans ce dépôt, ni recopié, ni compilé par nous : Docker télécharge l'image publiée.

- Open-Meteo 1.10.1, https://github.com/open-meteo/open-meteo : service `open-meteo` de `docker-compose.yml` (serveur météo
  inclus, météo éteinte d'origine), image `ghcr.io/open-meteo/open-meteo` épinglée par empreinte
  (`sha256:580d1da37525a0878fc9a9e6188c75a96523f109d1834886ff7d94e6f56b5d54`), **AGPL-3.0**. Données lues par ce
  serveur : **CC BY 4.0**, mention « Weather data by Open-Meteo.com » affichée avec les valeurs.
- Modèle météo `ecmwf_ifs025` du Centre européen pour les prévisions météorologiques à moyen terme (**ECMWF**,
  https://www.ecmwf.int/), lu par ce serveur : **CC BY 4.0** et conditions d'usage de l'ECMWF
  (https://apps.ecmwf.int/datasets/licences/general/, lues le 27/12/2026). « Based on data and products of the European
  Centre for Medium-Range Weather Forecasts (ECMWF) », affiché avec les valeurs et rendu par l'API. **Données modifiées** :
  converties par Open-Meteo ; la pression ramenée à l'altitude de l'antenne par le hub est signalée comme telle. L'ECMWF ne
  garantit pas ces données et n'est pas responsable de leur usage.

### À inventorier

Composants tiers compilés trouvés par le contrôle, **pas encore relevés** (version, commit,
licence, avis) : chacun aura sa ligne dans le tableau par sa propre PR. Rien n'est affirmé ici sur
leur version ni sur leur licence.

- Composants que Ginan range dans ses sources (`src/cpp/3rdparty/` : SOFA, IERS 2010, NRLMSISE, EGM96, JPL, magic_enum…) : licences **non vérifiées**.
- ArduPilot, https://github.com/ArduPilot/ardupilot : `.github/workflows/mavlink-sitl.yml` (étiquette `Copter-4.6.2`, lancement manuel seulement).
