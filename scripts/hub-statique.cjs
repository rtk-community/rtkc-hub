// SPDX-License-Identifier: AGPL-3.0-or-later
// Fichiers servis par le hub (ancienne interface, application web du rover, fonds de carte…) pour
// les essais Node. Le Makefile peut désigner une autre copie par HUB_STATIC.
//   const statique = require('./hub-statique.cjs');  statique('index.html'), statique('i18n', 'en.json')
'use strict';
const path = require('path');

module.exports = (...rel) => path.join(
  process.env.HUB_STATIC || path.resolve(__dirname, '../c/rtkc-hub/static'), ...rel);
