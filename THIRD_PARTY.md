# Code d'autres projets

Inventaire du code repris d'autres projets (règle d'AGENTS.md, § 4 quater). Licences compatibles
avec l'AGPL-3.0 seulement ; la mention de copyright d'origine reste en tête de chaque fichier.
Chaque emprunt est provisoire : on le remplace par notre propre version dès qu'on sait faire.

| Fichier(s) | Origine (projet, adresse) | Version ou commit | Licence | À remplacer par |
|---|---|---|---|---|
| `c_port/rover/tiers/sqlite/sqlite3.c`, `sqlite3.h` (amalgamation, non modifiée ; empreintes dans `c_port/rover/tiers/sqlite/README.md`) | SQLite, https://sqlite.org, copiée de la crate `libsqlite3-sys` 0.39.1 (celle que compile rusqlite 0.41 « bundled » pour `espace-rover/releve`) | SQLite 3.54.1 | domaine public | rien tant que le GeoPackage de releve en a besoin : exception SQLite de `c_port/REGLES.md` § 2 bis (on ne réécrit pas SQLite) ; à suivre la version du `Cargo.lock` d'espace-rover |
| `c/rtkc-hub/src/qr_tables.h` (produit par `tools/qr_tables.py`) | crate `qrcode` (kennytm), https://crates.io/crates/qrcode : tables de la norme ISO/IEC 18004 relevées dans ses sources | 0.14.1 | MIT OR Apache-2.0 | tables recalculées depuis la norme |
| `c/rtkc-hub/src/md_tables.h` (produit par `tools/markdown_tables.py`) | crate `pulldown-cmark`, https://crates.io/crates/pulldown-cmark (`src/entities.rs`, `src/puncttable.rs`) ; repliement de casse de la crate `unicase` | 0.12.2 ; 2.10.0 | MIT ; MIT OR Apache-2.0 | tables tirées des données HTML5 et Unicode |
| `c_port/src/gc_rtcm_tables.h` (produit par `c_port/tools/rtcm_rs_tables.py`) | crate `rtcm-rs`, https://crates.io/crates/rtcm-rs : champs et longueurs des messages relevés dans ses sources | 0.11.0 | MIT OR Apache-2.0 | tables tirées de la norme RTCM 10403 |
| `crates/station-core/src/ui/antennes-igs.js` (produit par `tools/antennes_igs.py`) | IGS, `igs20.atx`, https://files.igs.org/pub/station/general/igs20.atx : noms des antennes de récepteur et décalage G01 du centre de phase | fichier du 01/12/2026, SHA-256 `cc99f064…5c63f2c` (en tête du fichier produit) | données publiques de l'IGS. Réponse de l'IGS du 11/12/2026, de Tobias Kersten, président du comité des produits d'antennes de l'IGS : `igs20.atx` est utilisable, dans sa version actuelle ou une version antérieure, avec le logiciel libre. Citation recommandée par l'IGS : Johnston, G., Riddell, A., Hausler, G. (2017), « The International GNSS Service », *Springer Handbook of Global Navigation Satellite Systems*, pp. 967–982, Springer, https://doi.org/10.1007/978-3-319-42928-1_33. L'IGS a confirmé l'usage d'igs20.atx avec un logiciel libre ; elle ne s'est pas prononcée explicitement sur la redistribution de cet extrait. L'extrait `antennes-igs.js` reste dans l'export (décision du propriétaire) ; voir `docs/publication/reponse-igs.md` | rien : donnée de référence, à régénérer quand l'IGS publie une nouvelle version |
| `crates/hub/static/vendor/echarts/echarts.min.js` (fichier minifié officiel du paquet npm `echarts`, non modifié ; licences à côté : `LICENSE`, `NOTICE`, `LICENSE-d3`, `LICENSE-zrender`, voir `README.md` du dossier) | Apache ECharts, https://echarts.apache.org (paquet https://registry.npmjs.org/echarts/-/echarts-6.1.0.tgz, publié le 19/05/2026 ; comprend ZRender 6.1.0 et des morceaux de d3) | 6.1.0 ; empreinte npm `sha512-q0yaFPgg…pIyHZA==` vérifiée ; SHA-256 du fichier `b66b25ae…0d0fd0` (empreinte SRI dans `index.html`) | Apache-2.0 (ECharts) ; BSD-3-Clause (ZRender, d3) ; 0BSD (tslib) | rien tant que la carte de couverture VBS s'en sert (bibliothèque, pas de code recopié) ; suivie par la veille (`scripts/veille-outils.toml`) |
| `crates/hub/static/geo/` (fonds de carte en GeoJSON simplifié, produits par `tools/fonds_carte.sh` ; sources, dates et licences dans `geo/SOURCES.md` et `geo/index.json`) | Natural Earth, https://www.naturalearthdata.com (`ne_50m_admin_0_countries`, `ne_10m_admin_1_states_provinces`) ; IGN, ADMIN EXPRESS COG CARTO, https://geoservices.ign.fr/adminexpress (régions et départements de la France) | Natural Earth 5.1.1 ; ADMIN EXPRESS COG CARTO 4.0, édition du 01/01/2026 | domaine public (Natural Earth) ; Licence Ouverte 2.0 d'Etalab, attribution « IGN, ADMIN EXPRESS » affichée sous la carte | rien : données de référence, à refaire avec le script à chaque nouvelle édition |
| `crates/charte/polices/BricolageGrotesque-variable.ttf` (fichier d'origine non modifié, copié de `docs/maquettes/station-accueil/vigie/polices/`, SHA-256 `413e7357…2ac682`) et sa licence `OFL-BricolageGrotesque.txt` ; servis à `/polices/` par le hub C et la Station C, embarqués dans la Station C par `c_port/station-reseau/gen_ui.py` | Bricolage Grotesque (Mathieu Triay, https://github.com/ateliertriay/bricolage), copiée depuis Google Fonts, https://github.com/google/fonts (`ofl/bricolagegrotesque/BricolageGrotesque[opsz,wdth,wght].ttf`) | branche `main` du 06/12/2026 | SIL Open Font License 1.1 (licence servie avec la police) | rien : police de caractères, pas du code ; un sous-ensemble WOFF2 plus léger demanderait un outil absent de la machine (fontTools), et une version modifiée devrait vérifier les noms réservés de l'OFL |
| `c/rtkc-hub/tests/donnees/srtm/N31W008_toubkal_r3368_c290_32x32.bin` (extrait de 2 048 octets d'une tuile du relief, pour les essais seulement ; origine et empreintes dans `LISEZMOI.md` du dossier). Les tuiles complètes ne sont **jamais** dans le dépôt : l'administrateur les installe avec `deploy/srtm/installer-tuiles.py` (voir `docs/hub-c/srtm.md`) | SRTM (NASA/NGA, distribuée par l'USGS), par le jeu public Terrain Tiles d'AWS (Mapzen), https://elevation-tiles-prod.s3.amazonaws.com/skadi/N31/N31W008.hgt.gz | tuile du 26/04/2016, ETag `ee5e88c2…dd9f1-2`, SHA-256 de l'extrait `3657cf68…dda959` | domaine public (« SRTM data courtesy of the U.S. Geological Survey ») | rien : donnée d'essai |
| `c/rtkc-hub/tests/donnees/altimetrie/fr_ign_RAF20_paris.tif`, `.gtx` (extrait de 18 × 20 nœuds autour de Paris, pour les essais seulement ; origine et empreintes dans `LISEZMOI.md` du dossier). Les grilles complètes ne sont **jamais** dans le dépôt : l'administrateur les installe avec `deploy/altimetrie/installer-grilles.py` (voir `docs/hub-c/altimetrie.md`) | IGN, grille de conversion altimétrique RAF20, dans PROJ-data, https://github.com/OSGeo/PROJ-data (`fr_ign/fr_ign_RAF20.tif`) | PROJ-data 1.25.0, SHA-256 de la grille `dc0cc2a3…f25605` | Licence Ouverte Etalab 2.0 (crédit : « IGN – grille RAF20 ») | rien : donnée d'essai |
| `c/rtkc-hub/tests/donnees/altimetrie/us_nga_egm08_25_paris.tif`, `.gtx`, `us_nga_egm96_15_paris.tif`, `.gtx` (extraits de 12 × 14 et 6 × 8 nœuds autour de Paris, pour les essais seulement) | NGA (États-Unis), modèles EGM2008 et EGM96, dans PROJ-data (`us_nga/us_nga_egm08_25.tif`, `us_nga/us_nga_egm96_15.tif`) | PROJ-data 1.25.0, SHA-256 `4191d471…bef17a` et `db493027…e0b78d` | domaine public | rien : donnée d'essai |
| Grilles et dalles d'altitude **installées par l'administrateur** sous `MH_ALTI_DIR` (jamais dans le dépôt ni dans les images) par `deploy/altimetrie/installer-grilles.py`, qui écrit leur `SOURCES.txt` ; crédits affichés par le back-office (carte « Modèles d'altitude ») | géoïdes : IGN (RAF20, RAC23, RAF18b, RAGTBT2016, RAMART2016, RAR07, GGGUY15, GGM23v2, RASPM2018) et NGA (EGM2008, EGM96), par PROJ-data ; relief : IGN RGE ALTI et BD ALTI (Géoplateforme) ; Copernicus DEM GLO-30 et GLO-90 (jeu public d'AWS Open Data) | PROJ-data 1.25.0 (taille et SHA-256 de chaque grille dans le script) ; dalles Copernicus vérifiées par leur ETag | IGN : Licence Ouverte Etalab 2.0 ; NGA : domaine public ; Copernicus DEM : licence d'accès libre et gratuit de l'Union européenne et de l'ESA, avec la mention « produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS by the European Union and ESA; all rights reserved » (texte exact de la licence **non relu** : le site de l'ESA n'était pas joignable depuis l'environnement de travail ; à vérifier par le propriétaire) | rien : données installées à part, jamais redistribuées par le dépôt |
| `docs/maquettes/station-accueil/vigie/polices/` : `BricolageGrotesque-variable.ttf`, `IBMPlexSans-variable.ttf`, `IBMPlexMono-Regular.ttf`, `-Medium.ttf`, `-SemiBold.ttf` (fichiers d'origine non modifiés, licences `OFL-*.txt` à côté ; empreintes dans `polices/README.md`) | Bricolage Grotesque (Mathieu Triay, https://github.com/ateliertriay/bricolage) et IBM Plex (IBM), copiés depuis Google Fonts, https://github.com/google/fonts | branche `main` du 06/12/2026 | SIL Open Font License 1.1 (nom réservé « Plex ») | rien : polices de caractères, pas du code ; à reprendre pour l'interface de la Station si le style est retenu |
| `crates/station-core/src/firmware_unicore.rs` : protocole du chargeur série des récepteurs Unicore UM980/UM982 (séquence d'entrée, XMODEM-1K et sa somme de contrôle), **réécrit en Rust** (aucune ligne de C copiée) ; mention de droits et texte BSD-3 complets en tête du fichier | Decipede, https://github.com/philippebourcier/decipede (`src/um980_fw.c`) | commit non noté à l'écriture ; dernier commit connu de la veille : `56a8b808` (8 octobre 2026), à confirmer | BSD-3-Clause (« Copyright (c) 2026, the decipede authors ») | protocole décrit par Unicore, ou relevé sur un UM980 de banc |
| `crates/hub/static/vendor/leaflet/` : `leaflet.js`, `leaflet.css`, `images/` (fichiers du paquet publié, licence `LICENSE` à côté) | Leaflet, https://leafletjs.com | 1.9.4 | BSD-2-Clause | rien de prévu (carte du back-office) |


Les trois fichiers de tables (`qr_tables.h`, `md_tables.h`, `gc_rtcm_tables.h`) sont des **tables de données** produites par un script depuis les sources des
crates (aucune fonction recopiée) ; le C qui s'en sert est écrit pour le dépôt.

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
| MRTKLIB, bibliothèque `libmrtklib.a` (cible CMake `mrtklib`), liée statiquement à `vbsd` | `deploy/docker/vbsd.Dockerfile` (image du service `vbsd`, `docker-compose.yml`, profil `vbs`) ; `scripts/build-vbsd.sh` (construction native, dans `~/vbsd/MRTKLIB` par défaut ; employé par la CI, `.github/workflows/ci.yml`), qui lit le commit dans le Dockerfile | H. Shiono et le projet MRTKLIB, https://github.com/h-shiono/MRTKLIB | **v0.7.19**, commit `84fca367d749946c5cf83b8fc8eda0e65e4e5827` (étiquette `v0.7.19`, commit du 30/11/2026 ; correspondance vérifiée le 10/12/2026 par `git ls-remote` sur le dépôt d'origine) | BSD-2-Clause | texte ci-dessous ; conservé dans l'image sous `/usr/share/doc/vbsd/LICENSE.mrtklib` |
| MRTKLIB, programme `mrtk` (cible CMake `mrtk`), moteur de référence du banc | `bench/mrtklib/Dockerfile` (étape `mrtk`, dans `/opt/mrtklib` de l'image `rtkc-banc-mrtklib`, flux `.github/workflows/banc-moteur.yml`) ; la même source est compilée à la main par `bench/vbs-alternative/README.md` | H. Shiono et le projet MRTKLIB, https://github.com/h-shiono/MRTKLIB | **v0.7.19**, commit `84fca367d749946c5cf83b8fc8eda0e65e4e5827` (étiquette `v0.7.19`, le même que `vbsd` ; correspondance vérifiée le 13/12/2026 par `git ls-remote` sur le dépôt d'origine). Le banc est passé de v0.7.17 à v0.7.19 avec la veille du 13/12/2026 ; `bench/vbs-alternative/README.md` décrit encore la compilation à la main de v0.7.17 (commit noté dans ce fichier), version de ses mesures | BSD-2-Clause | texte ci-dessous ; conservé dans l'image avec la source (`/opt/mrtklib/LICENSE`) |

Les deux usages emploient la **même version** de MRTKLIB (v0.7.19). La compilation à la main de
`bench/vbs-alternative/README.md` reste en v0.7.17. Le fichier `LICENSE` est identique aux deux commits (SHA-256
`90ec2bfa1dc636d8656028e932c44933b8178cfd5b8963af3259fa9b989b7d19`).

### Avis de licence de MRTKLIB (à conserver)

Texte exact du fichier `LICENSE` de MRTKLIB aux commits `84fca367d749946c5cf83b8fc8eda0e65e4e5827`
et `f4d5a02c2ed954f5f90d5ddb94b9ec4cac5fc12c`. La licence demande de le garder avec la source et de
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

### À inventorier

Composants tiers compilés trouvés par le contrôle, **pas encore relevés** (version, commit,
licence, avis) : chacun aura sa ligne dans le tableau par sa propre PR. Rien n'est affirmé ici sur
leur version ni sur leur licence.

- Ginan (Geoscience Australia), https://github.com/GeoscienceAustralia/ginan : `deploy/ginan/Dockerfile` (étiquette, pas de commit épinglé).
- Pilote C++ de MongoDB, https://github.com/mongodb/mongo-cxx-driver : `deploy/ginan/Dockerfile` (étiquette, pas de commit épinglé).
- ArduPilot, https://github.com/ArduPilot/ardupilot : `.github/workflows/mavlink-sitl.yml` (étiquette `Copter-4.6.2`, lancement manuel seulement).
