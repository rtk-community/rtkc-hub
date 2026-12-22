# Diagnostic avant/après côte à côte (hors protocole)

**Ce n'est pas une mesure du protocole** (`../../vigie-vitesse-criteres.md`) et elle ne remplace pas
la passe « après » (`../apres.json`). Faite après celle-ci, parce que la machine partagée était
nettement plus chargée pendant la passe « après » que pendant la passe « avant », pour séparer
l'effet du code de celui de la charge.

Deux hubs optimisés lancés en même temps sur 127.0.0.1, chacun sur sa base remplie par
`c/rtkc-hub/tools/base_vigie_vitesse.sql` et migrée par lui-même : l'ancien (`1f5cc63`, même code du
hub que la mesure « avant ») et le nouveau (`1b4d924`, celui de la mesure « après »). Quatre
parcours de chaque, alternés (avant, après ; après, avant ; …), chacun par
`scripts/banc-vigie-vitesse.cjs --tours 1` (un tour de chauffe et un tour mesuré, ralenti 4 ×).
Fichiers : `avant-N.json` et `apres-N.json`, N = numéro du parcours (0 à 3), même format que
`../avant.json`.

Lecture : § 6.4 du protocole.
