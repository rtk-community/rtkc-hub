# Outils de construction et d'essai

Compilateurs, valgrind, AFL++, gitleaks, shellcheck, ruff, flawfinder, playwright-core, cargo-audit,
georinex, mapshaper, ArduPilot (simulateur).

- Rôle : construire et contrôler, dans la CI ou sur la machine d'un développeur. Jamais livrés, jamais
  appelés par une installation.
- Version : dans le flux ou le script qui les emploie (`.github/workflows/`, `.github/scripts/`,
  `tools/fonds_carte.sh`).
- Licences : non vérifié.
- Les clients d'essai du caster (RTKLIB 2.4.2, ntripclient, pygnssutils, wasm3) et ses bibliothèques
  (WAMR, nats.c) appartiennent au dépôt du caster. `caster/` est une copie épinglée : leur rangement se
  fait là-bas.
