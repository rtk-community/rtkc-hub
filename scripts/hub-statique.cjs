// SPDX-License-Identifier: AGPL-3.0-or-later
// Fichiers servis par le hub (ancienne interface, application web du rover, fonds de carte…) pour
// les essais Node. Ce ne sont pas du Rust : ils sont dans crates/hub/static tant que le hub Rust
// existe, puis dans c/rtkc-hub/static (sortie du Rust, docs/hub-c/sortie-du-rust.md).
// Ordre : variable HUB_STATIC (posée par le Makefile du hub C), c/rtkc-hub/static, crates/hub/static.
//   const statique = require('./hub-statique.cjs');  statique('index.html'), statique('i18n', 'en.json')
'use strict';
const fs = require('fs');
const path = require('path');

const racine = path.resolve(__dirname, '..');

function dossier() {
  if (process.env.HUB_STATIC) return process.env.HUB_STATIC;
  const vus = [path.join(racine, 'c/rtkc-hub/static'), path.join(racine, 'crates/hub/static')];
  return vus.find((d) => fs.existsSync(d)) || vus[0];
}

module.exports = (...rel) => path.join(dossier(), ...rel);
