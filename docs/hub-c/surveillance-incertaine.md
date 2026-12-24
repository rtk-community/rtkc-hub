# Hub C : la surveillance dit « ne peut pas juger »

Propre au hub C (le hub Rust garde l'ancien comportement). **Éteint par défaut.** Code :
`c/rtkc-hub/src/watch.h` et `src/watch.c` (`mh_diagnose_c`), `src/watch_db.c` (lecture du réglage à
chaque passage), `src/routes_watch_incertain.c` (réglage) ; page Vigie « Bases › Modération ». Essais :
`tests/test_watch_incertain.c` (`make watch-incertain-check`) et `tools/essai_watch_incertain.py`
(`make essai-watch-incertain`).

## 1. Le défaut

La surveillance automatique cherche d'abord une anomalie : station muette, antenne déplacée, accès
internet, équipement. Si elle n'en trouve aucune, elle écrit « conforme », avec une confiance de
90 %, dès qu'il y a des données. Ce « conforme » est écrit même quand rien ne permet de dire que
l'antenne n'a pas bougé :

| Cas | Ce que le hub écrivait |
|---|---|
| aucune position assez précise sur la période (PPP, RTK ou réseau) | « flux régulier, pas de signe de déplacement », confiance 90 % |
| une ou deux solutions seulement, même à plusieurs mètres de la référence | « stable : écart PPP 5.000 m… », confiance 90 % |
| écart médian au-delà du seuil d'alerte, mais moins de 80 % des solutions au-delà | « stable : écart… », confiance 90 % |
| écart médian sous le seuil, mais 80 % des solutions ou plus au-delà | « stable : écart… », confiance 90 % |

Dans ces quatre cas, la règle « antenne déplacée » ne peut pas conclure (il lui faut 3 solutions et
80 % des solutions au-delà du seuil). Le hub ne peut pas non plus conclure que tout va bien.

## 2. Ce qui change quand le réglage est allumé

Un « conforme » qui tombe dans l'un des quatre cas devient **« ne peut pas juger »** (verdict
`uncertain`), confiance 0 %, avec la raison en clair :

- `ne peut pas juger : flux régulier, mais aucune position assez précise n'a été calculée (PPP, RTK ou réseau)`
- `ne peut pas juger : 2 solution(s) PPP seulement, il en faut 3 au moins (écart 5.000 m (horizontal) / -1.250 m (vertical))`
- `ne peut pas juger : écart PPP 0.080 m (horizontal) / +0.010 m (vertical) au-delà du seuil, mais pour 60 % des solutions seulement (il en faut 80 %)`
- `ne peut pas juger : écart PPP 0.030 m (horizontal) / +0.020 m (vertical) sous le seuil, mais 90 % des solutions au-delà`

Quand la position vient de l'ajustement du réseau de lignes de base, il n'y a pas de pourcentage :
le contrôle du réseau dit seulement « déplacée » ou non. Les deux dernières raisons s'écrivent alors :

- `ne peut pas juger : écart réseau 0.080 m (horizontal) / +0.010 m (vertical) au-delà du seuil, mais le contrôle du réseau ne dit pas que l'antenne a bougé`
- `ne peut pas juger : écart réseau 0.030 m (horizontal) / -0.020 m (vertical) sous le seuil, alors que le contrôle du réseau dit que l'antenne a bougé`

Rien d'autre ne change :

- les anomalies passent avant, comme aujourd'hui (une base muette reste « hors ligne ») ;
- un « conforme » appuyé par 3 solutions cohérentes ou plus reste « conforme », avec le même texte ;
- « ne peut pas juger » ne lève aucune alerte, ne prévient personne et ne change l'état d'aucune
  base. Une base rétrogradée par la surveillance n'est rétablie que sur un « conforme » : elle
  n'est donc pas rétablie sur un « ne peut pas juger » ;
- une alerte « antenne déplacée » déjà ouverte **reste ouverte, telle quelle** : le hub ne sait
  plus dire si l'antenne est revenue, il ne ferme donc pas l'alerte de lui-même. Elle se ferme au
  premier « conforme » ; en attendant, elle peut être marquée « prise en compte » dans la page
  Alertes ;
- les autres alertes de la surveillance (accès internet, équipement, hors ligne) se ferment comme
  pour « conforme » : le flux est mesuré, et il est régulier.

**Aucun seuil nouveau.** Les deux nombres employés (3 solutions, 80 % des solutions) sont ceux que
la règle « antenne déplacée » emploie déjà, et le seuil d'écart est le « seuil d'avertissement » de
la surveillance, déjà réglable dans la page.

## 3. Le réglage

Clé `surveillance:incertitude` de la table `settings`, valeur `{"enabled": true}` ou
`{"enabled": false}`. Absente ou illisible : éteint. Une valeur illisible est écrite une fois au
journal de la surveillance (« réglage … illisible ») et signalée par `setting_unreadable`.

- `GET /api/v1/watch/uncertainty` (équipe du réseau) : `{enabled, origin, default_enabled,
  setting_unreadable, min_solutions, min_share}` ;
- `PUT /api/v1/watch/uncertainty` (administrateur) : `{enabled: bool}`. Chaque changement est écrit
  au journal de modération (`watch_uncertainty_on`, `watch_uncertainty_off`) et au journal du hub ;
- Vigie, « Bases › Modération », bloc « Surveillance automatique » : un interrupteur, vert une fois
  allumé. Les bases concernées sont dans le bloc « Bases que le hub ne peut pas juger », avec la
  raison ; elles ne sont plus comptées dans « Anomalies détectées ». Seul l'administrateur change
  ce réglage : pour les autres comptes, la page montre son état et le dit.

Le réglage est lu à chaque passage de la surveillance : le diagnostic de
chaque base suit au passage suivant, à l'allumage comme à l'extinction.

Retour arrière : éteindre l'interrupteur, ou `DELETE FROM settings WHERE key =
'surveillance:incertitude';`. Aucune table ni colonne nouvelle.

## 4. Écart avec le hub Rust

Voulu et déclaré dans `c/rtkc-hub/banc/ecarts_c.json` (rubrique `tables` : la ligne du réglage et
les lignes `base_watch` de verdict `uncertain`). Réglage éteint, `mh_diagnose_c` rend exactement ce
que rend le diagnostic commun avec le Rust (`mh_diagnose`, qui n'est pas modifié) : même verdict,
même confiance, même texte, octet pour octet (`tests/test_watch_incertain.c`, 2 166 jeux
d'indices). Le banc compare donc les deux hubs comme avant. La page « Bases › Modération » affiche
les diagnostics dans la langue choisie (français ou anglais).

## 5. Limites connues

- Une base dont aucun calcul de position n'est activé (ni PPP, ni RTK, ni réseau) tombe dans le
  premier cas : réglage allumé, elle est dite « ne peut pas juger », ce qui est vrai pour le
  déplacement de l'antenne, mais peut concerner beaucoup de bases d'un réseau où le PPP n'est pas
  activé partout.
- La dispersion des solutions (écart-type, étalement) n'est pas regardée : il faudrait un seuil
  chiffré qui n'existe pas dans le code.
- Une alerte « antenne déplacée » gardée ouverte ne se ferme pas toute seule tant que le hub ne
  peut pas juger. Cas à connaître : une base sans calcul de position, dont l'alerte venait de la
  position déclarée (message RTCM 1005), puis dont la position déclarée est corrigée : l'alerte
  reste ouverte tant qu'aucune position n'est calculée pour cette base. Pour la fermer : activer
  un calcul de position pour la base, ou éteindre le réglage (le diagnostic redevient « conforme »
  au passage suivant).
- Sur l'accueil, « ne peut pas juger » n'est pas donné pour cause d'une base muette : la cause
  affichée reste le message de son alerte, comme pour « conforme ».
- Un changement d'antenne non déclaré (même support, autre modèle) n'est pas détecté par ce
  réglage.
