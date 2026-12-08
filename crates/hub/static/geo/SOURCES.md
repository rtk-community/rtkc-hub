# Fonds de carte de l'écran VBS

Fichiers GeoJSON simplifiés, chargés à la demande par la carte de couverture VBS du hub :

| Fichier | Contenu | Source |
|---|---|---|
| `monde.json` | un polygone par pays : `id` (code ADM0_A3), `nom` (français), `en`, `cont` (continent) | Natural Earth 5.1.1, `ne_50m_admin_0_countries`, simplifié à 12 km |
| `pays/<ADM0_A3>.json` | régions ou États du pays (`id`, `nom`, `en`, `type`) | Natural Earth 5.1.1, `ne_10m_admin_1_states_provinces`, simplifié à 3 km |
| `pays/FRA.json` | les 18 régions françaises (code INSEE) | IGN, ADMIN EXPRESS COG CARTO 4.0, édition du 01/01/2026 (`ADMIN-EXPRESS-COG-CARTO_4-0__GPKG_WGS84G_FRA_2026-01-01`), couche `region`, simplifiée à 1 km |
| `fr/<code région>.json` | les départements de la région (code INSEE) | même source IGN, couche `departement`, simplifiée à 500 m |
| `mers.json` | une entité par mer, golfe, détroit… : `id` (« NE » + ne_id), `nom` (français), `en` ; rangées de la plus petite à la plus grande | Natural Earth 5.1.2, `ne_10m_geography_marine_polys`, simplifié à 0,05° (environ 5 km) par `c/rtkc-hub/tools/fond_mers.py` (sert au hub C seulement : nom de la mer sous un rover en mer) |
| `index.json` | sources, taille et empreinte SHA-256 de chaque fichier | produit par le script |

Licences : Natural Earth est dans le **domaine public**. ADMIN EXPRESS est publié par l'IGN sous la
**Licence Ouverte 2.0** (Etalab) : réutilisation libre, avec mention de la source et de la date de
mise à jour (affichées sous la carte : « IGN, ADMIN EXPRESS COG CARTO, édition 2026 »).

Les frontières sont celles des sources (Natural Earth montre les limites de fait) et restent
indicatives ; la simplification déplace les côtes et les limites de quelques centaines de mètres à
quelques kilomètres : les chiffres par territoire sont donc approchés au bord.

Refaire les fichiers (téléchargement de 145 Mo, environ 600 Mo de disque pendant le calcul) :

    tools/fonds_carte.sh [dossier de travail]

Le script vérifie l'empreinte de chaque archive téléchargée, simplifie avec mapshaper (version
figée), découpe par pays et par région, écrit `index.json` et reporte son empreinte dans
`const GEO = …` de `crates/hub/static/index.html`. Deux exécutions donnent des fichiers identiques
à l'octet près (vérifié le 02/12/2026).

`mers.json` ne vient pas de `tools/fonds_carte.sh` : après ce script, relancer
`python3 -I c/rtkc-hub/tools/fond_mers.py ne_10m_geography_marine_polys.geojson` (il réinscrit
`mers.json` et sa source à `index.json` et remet à jour la ligne `const GEO` d'`index.html`).
