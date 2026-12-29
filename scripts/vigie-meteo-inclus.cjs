// SPDX-License-Identifier: AGPL-3.0-or-later
// Ce que le vrai hub C rend d'origine pour la météo, partagé par les faux hubs des essais d'écran : l'adresse du
// serveur Open-Meteo inclus. Relue dans les sources du hub : un essai ne peut pas garder une adresse que le hub n'a plus.
'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const SRC = path.resolve(__dirname, '..', 'c/rtkc-hub/src');

function chaine(texte, debut) {
  const i = texte.indexOf('#define ' + debut);
  assert.ok(i >= 0, debut + ' : absent des sources du hub');
  let bloc = '';
  for (const l of texte.slice(i).split('\n')) { bloc += l + '\n'; if (!l.trimEnd().endsWith('\\')) break; }
  return bloc;
}
const morceaux = (bloc) => (bloc.replace(/\/\*[\s\S]*?\*\//g, '').match(/"[^"]*"|MH_METEO_LOCAL_HOTE/g) || []);
const h = fs.readFileSync(path.join(SRC, 'meteo_sources.h'), 'utf8');
const HOTE = morceaux(chaine(h, 'MH_METEO_LOCAL_HOTE "')).filter((m) => m[0] === '"')[0].slice(1, -1);
const AVANT = morceaux(chaine(h, 'MH_METEO_LOCAL_URL_AVANT')).map((m) => (m[0] === '"' ? m.slice(1, -1) : HOTE)).join('');
const URL_HUB = AVANT + morceaux(chaine(h, 'MH_METEO_LOCAL_URL MH_METEO_LOCAL_URL_AVANT')).map((m) => m.slice(1, -1)).join('');
assert.ok(/^http:\/\/open-meteo:8080\/v1\/forecast\?.*models=ecmwf_ifs025/.test(URL_HUB), 'adresse du serveur inclus relue : ' + URL_HUB);

// La règle du hub (mh_meteo_module_local, rendue dans `included_server`) : l'adresse d'origine, à l'identique.
const locale = (url) => url === URL_HUB;
// Ce que le hub rend dans `attribution` : l'ECMWF n'y est que si l'adresse nomme un de ses modèles.
const mention = (url) => ({ text: 'Weather data by Open-Meteo.com', url: 'https://open-meteo.com/', license: 'CC BY 4.0', license_url: 'https://creativecommons.org/licenses/by/4.0/', modified: null,
  model: url.includes('ecmwf_') ? { name: 'ECMWF', text: 'Based on data and products of the European Centre for Medium-Range Weather Forecasts (ECMWF)', url: 'https://www.ecmwf.int/' } : null });
module.exports = { URL_HUB, locale, mention };
