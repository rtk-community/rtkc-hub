#!/usr/bin/env bash
# Fonds de carte administratifs de l'écran VBS du hub (crates/hub/static/geo/), refaits depuis la
# source. Rien n'est inventé ni retouché à la main : téléchargement, contrôle d'empreinte,
# simplification (mapshaper), découpe par pays et par région, puis index (geo/index.json) avec
# l'empreinte SHA-256 de chaque fichier, que la page vérifie avant de s'en servir.
#
# Sources (voir crates/hub/static/geo/SOURCES.md) :
#   - Natural Earth 5.1.1 (domaine public) : pays (1:50 M) et régions/États (admin-1, 1:10 M) ;
#   - IGN ADMIN EXPRESS COG CARTO 4.0, édition 2026-01-01 (Licence Ouverte 2.0) : régions et
#     départements de la France.
#
# Outils : curl, unzip, 7z (paquet p7zip-full), node (>= 18) et npx (mapshaper, version figée).
# Usage : tools/fonds_carte.sh [dossier de travail]   (environ 600 Mo de disque pendant le calcul)
set -euo pipefail

ICI=$(cd "$(dirname "$0")/.." && pwd)
SORTIE="$ICI/crates/hub/static/geo"
TRAVAIL=${1:-$(mktemp -d)}
MAPSHAPER_VERSION=0.7.101

NE=https://naciscdn.org/naturalearth
NE_FICHIERS=(
  "50m/cultural/ne_50m_admin_0_countries.zip 5fed433373581fa648920435f937d95f2d3c0200e067409c6478dcdf1b853139"
  "10m/cultural/ne_10m_admin_1_states_provinces.zip efc59726337323058f9446210adc96673179cd344e053666ee3d28cb58ba2b05"
)
IGN_NOM=ADMIN-EXPRESS-COG-CARTO_4-0__GPKG_WGS84G_FRA_2026-01-01
IGN_URL=https://data.geopf.fr/telechargement/download/ADMIN-EXPRESS-COG-CARTO/$IGN_NOM/$IGN_NOM.7z
IGN_SHA256=40269cb76a80c144a7b6ad247e122ccf911d10b039d07eb054ae93770b90de28

ms() { npx --yes "mapshaper@$MAPSHAPER_VERSION" -quiet "$@"; }
telecharge() { # url fichier sha256
  [ -f "$2" ] || curl -fsSL --retry 3 -o "$2" "$1"
  echo "$3  $2" | sha256sum -c --quiet - || { echo "empreinte inattendue : $2 (la source a changé : vérifier puis mettre à jour ce script)" >&2; exit 1; }
}

mkdir -p "$TRAVAIL/src"
cd "$TRAVAIL"
for l in "${NE_FICHIERS[@]}"; do
  set -- $l
  f=src/$(basename "$1")
  telecharge "$NE/$1" "$f" "$2"
  unzip -oq "$f" -d src
done
telecharge "$IGN_URL" src/ign.7z "$IGN_SHA256"
7z e -y -r -osrc src/ign.7z '*.gpkg' >/dev/null
GPKG=$(ls src/*.gpkg)

rm -rf "$SORTIE/pays" "$SORTIE/fr" "$SORTIE/monde.json" "$SORTIE/index.json"
mkdir -p "$SORTIE/pays" "$SORTIE/fr"

# Monde : un polygone par pays (identifiant ADM0_A3, nom français et anglais, continent).
ms -i src/ne_50m_admin_0_countries.shp \
  -simplify interval=12000 keep-shapes \
  -each 'id=ADM0_A3, nom=NAME_FR||NAME, en=NAME_EN||NAME, cont=CONTINENT' \
  -filter-fields id,nom,en,cont \
  -o "$SORTIE/monde.json" format=geojson precision=0.01

# Régions/États de chaque pays (Natural Earth admin-1), un fichier par pays ; la France vient de l'IGN.
ms -i src/ne_10m_admin_1_states_provinces.shp \
  -filter 'adm0_a3 != "FRA"' \
  -simplify interval=3000 keep-shapes \
  -each 'id=(iso_3166_2 && iso_3166_2.indexOf("~") < 0 && iso_3166_2 != "-99") ? iso_3166_2 : adm1_code, nom=name_fr||name, en=name_en||name, type=type_en' \
  -filter-fields adm0_a3,id,nom,en,type \
  -split adm0_a3 \
  -filter-fields id,nom,en,type target=* \
  -o "$SORTIE/pays/" format=geojson precision=0.001

# France (IGN) : régions dans pays/FRA.json, départements par région dans fr/<code région>.json.
ms -i "$GPKG" layers=region \
  -simplify interval=1000 keep-shapes \
  -each 'id=code_insee, nom=nom_officiel, en=nom_officiel, type="Région"' \
  -filter-fields id,nom,en,type \
  -o "$SORTIE/pays/FRA.json" format=geojson precision=0.001
ms -i "$GPKG" layers=departement \
  -simplify interval=500 keep-shapes \
  -each 'id=code_insee, nom=nom_officiel, en=nom_officiel, reg=code_insee_de_la_region, type="Département"' \
  -filter-fields id,nom,en,reg,type \
  -split reg \
  -filter-fields id,nom,en,type target=* \
  -o "$SORTIE/fr/" format=geojson precision=0.001

# Index : sources, et pour chaque fichier sa taille et son empreinte (contrôlées par la page).
node - "$SORTIE" "$IGN_NOM" "$MAPSHAPER_VERSION" <<'JS'
const fs = require('fs'), path = require('path'), crypto = require('crypto');
const [dir, ign, msv] = process.argv.slice(2);
// Petits territoires de l'admin-1 absents du fond des pays (1:50 M) : sans pays à ouvrir, on les retire.
const pays = new Set(JSON.parse(fs.readFileSync(path.join(dir, 'monde.json'), 'utf8')).features.map((f) => f.properties.id));
for (const f of fs.readdirSync(path.join(dir, 'pays'))) if (!pays.has(f.replace(/\.json$/, ''))) fs.unlinkSync(path.join(dir, 'pays', f));
const files = {};
const walk = (d) => { for (const e of fs.readdirSync(d, { withFileTypes: true })) {
  const p = path.join(d, e.name);
  if (e.isDirectory()) walk(p);
  else if (e.name.endsWith('.json') && e.name !== 'index.json') {
    const b = fs.readFileSync(p);
    files[path.relative(dir, p).split(path.sep).join('/')] = { bytes: b.length, sha256: crypto.createHash('sha256').update(b).digest('base64') };
  }
} };
walk(dir);
const sorted = Object.fromEntries(Object.keys(files).sort().map((k) => [k, files[k]]));
const index = {
  sources: [
    { name: 'Natural Earth 5.1.1', url: 'https://www.naturalearthdata.com', licence: 'domaine public', layers: 'ne_50m_admin_0_countries, ne_10m_admin_1_states_provinces' },
    { name: 'IGN ADMIN EXPRESS COG CARTO 4.0 (édition 2026-01-01)', url: 'https://geoservices.ign.fr/adminexpress', licence: 'Licence Ouverte 2.0 (Etalab)', file: ign },
  ],
  tool: 'mapshaper ' + msv + ' (tools/fonds_carte.sh)',
  files: sorted,
};
fs.writeFileSync(path.join(dir, 'index.json'), JSON.stringify(index, null, 1) + '\n');
// La page vérifie l'index par son empreinte : on la reporte dans index.html (version = début de l'empreinte).
const buf = fs.readFileSync(path.join(dir, 'index.json'));
const hex = crypto.createHash('sha256').update(buf).digest('hex'), sri = 'sha256-' + crypto.createHash('sha256').update(buf).digest('base64');
const page = path.join(dir, '..', 'index.html');
const html = fs.readFileSync(page, 'utf8');
const re = /const GEO = \{ version: '[^']*', index: 'geo\/index\.json\?v=[^']*', indexSri: '[^']*' \};/;
if (!re.test(html)) throw new Error('ligne « const GEO = … » introuvable dans index.html');
fs.writeFileSync(page, html.replace(re, `const GEO = { version: '${hex.slice(0, 12)}', index: 'geo/index.json?v=${hex.slice(0, 12)}', indexSri: '${sri}' };`));
console.log(Object.keys(sorted).length + ' fichiers, ' + Object.values(sorted).reduce((a, f) => a + f.bytes, 0) + ' octets');
JS
