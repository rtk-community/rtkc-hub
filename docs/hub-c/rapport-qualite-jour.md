# Hub C : un rapport de qualité par base et par jour

Propre au hub C (le hub Rust répond 404). **Éteint d'origine** : tant qu'il l'est, aucun rapport n'est écrit.
Code : `c/rtkc-hub/src/rapport_qualite.c` (règles), `src/rapport_qualite_db.c` (lecture des mesures, dans
`mh-poller` et `mh-hubctl purge`), `src/routes_rapport_qualite.c` (routes), migration
`0190_rapport_qualite_jour.sql` ; page Vigie « Bases › Rapports de qualité » (`vigie/bases-qualite.html`).
Essais : `make rapport-qualite-check`, `make rapport-qualite-valgrind`, `make vigie-rapport-qualite-check`,
`make essai-rapport-qualite`.

## 1. Ce que c'est

Pour chaque base suivie et chaque jour UTC terminé, un verdict :

- **échoué** : au moins un critère échoue ;
- **ne peut pas juger** : aucun critère n'échoue, mais l'un d'eux manque de mesures ;
- **réussi** : tous les critères contrôlés sont bons.

Le rapport n'emploie **que des mesures que le hub a déjà** : contrôle qualité des flux (`stream_qc`, une
fenêtre toutes les 10 s), signaux (`stream_sky`, une fenêtre par minute), solutions PPP (`base_ppp`), alertes de
silence (`alerts`). Il ne mesure rien de plus et ne lève aucune alerte.

**Aucune moyenne de la journée ne sert à juger.** La pire valeur et son heure sont toujours dans le rapport.

## 2. Allumer

Vigie, **Bases › Rapports de qualité**, interrupteur « Rapport journalier par base » (administrateur). Le premier
rapport porte sur la veille et arrive dans l'heure. Ensuite, chaque jour est jugé après minuit UTC, 5 minutes au
moins après sa fin. Après un arrêt du hub, les 7 derniers jours manquants sont rattrapés, si leurs mesures sont
encore là. Éteindre garde les rapports déjà écrits.

Par l'API : `PUT /api/v1/quality-reports {"enabled": true}` (journalisé).

## 3. Les critères

| Critère | Une minute (ou une heure) est mauvaise si | D'où vient le seuil |
|---|---|---|
| Flux reçu | une fenêtre de 10 s sans aucune trame valide, ou silence prouvé par une alerte ouverte | — |
| Latence | la latence moyenne d'une fenêtre de 10 s dépasse 2 000 ms | alerte de latence, `ALERT_LATENCY_MS` |
| Trames rejetées | plus de 1 % de rejets CRC parmi les candidats d’une fenêtre (valides + rejetés). Si tous sont rejetés, le taux vaut 100 %. Sans candidat, il est inconnu. | alerte « trames rejetées » |
| Score santé | moins de 50 dans une fenêtre | alerte « score santé » |
| Position annoncée (1005 ou 1006) | à plus de 0,05 m de la référence ; sans aucune 1005 depuis plus de 60 s, la minute est non mesurée | alerte de position, `ALERT_POSITION_M` |
| Qualité des signaux, par heure | multitrajet d'une constellation d'au moins 0,30 m, ou sauts de phase d'au moins 1 pour 1 000, ou 95 % des données ou moins | « conforme IGS » de la page Signal |
| Position calculée (PPP), par heure | médiane au-delà du seuil de mouvement **et** 80 % des solutions au-delà | règle « antenne déplacée » de la surveillance, avec son seuil |

Échec :

- critères à la minute : **5 minutes mauvaises de suite**, ou **15 dans la journée** ;
- critères à l'heure : **une seule heure mauvaise**.

Un trou de mesure ne coupe pas une suite de minutes mauvaises : seule une bonne minute la coupe.

## 4. « Ne peut pas juger » et « non contrôlé »

« Ne peut pas juger », avec la raison :

- aucune mesure, ou moins de 95 % des mesures attendues ;
- critères à la minute : minutes mauvaises et minutes non mesurées atteignent **ensemble** 5 de suite ou 15 dans la
  journée. Une coupure courte ne laisse souvent aucune mesure ni aucune alerte : le hub ne peut pas la prouver,
  mais il ne dit pas « réussi ». Un redémarrage du contrôle qualité de plus de 5 minutes a le même effet ;
- une minute compte comme mesurée à partir de 40 s contrôlées ; une heure de signaux est jugée à partir de
  30 minutes mesurées, une heure de PPP à partir de 3 solutions fixées et précises (comme la surveillance) ;
- des solutions PPP partagées (médiane au-delà sans les 80 %, ou l'inverse) ;
- le détail du jour a déjà été résumé par heure (`QC_DETAIL_DAYS`) : il ne reste que des moyennes. Le rapport est
  écrit avant ce résumé ; ce cas n'arrive que pour un jour rattrapé trop tard.

Depuis la version 2 des règles, seules les minutes des heures qui atteignent le seuil de 30 minutes
entrent dans la couverture de 95 % du critère de qualité des signaux. Les pires valeurs des heures plus courtes
restent visibles dans le détail. Les rapports déjà enregistrés en version 1 gardent leur verdict.

**Un silence ne compte contre la base que s'il est prouvé.** Une minute sans mesure est un silence de la base si une
alerte `base:silent` ou `qc:unreachable` est ouverte et que le hub était en marche cette minute-là (relevé de la
machine, ou contrôle d'une autre base). Une alerte ne prouve plus rien dès que la base a été reçue après son
ouverture. Ni ce silence ni une fenêtre vide ne comptent, et la minute est « non mesurée », dans ces trois cas :

- le caster du hub ou son contrôle qualité est en panne (alerte `caster:down` ou `hub:qc_stalled`) ;
- la base est en quarantaine ou archivée à ce moment-là (historique des états, `station_events`) ;
- aucune autre base suivie n'est reçue non plus, alors qu'une autre au moins devrait l'être (reçue dans les
  10 minutes d'avant, ou en alerte de silence) : l'accès réseau du hub est peut-être coupé.

Le hub ne reconnaît donc pas toutes ses propres pannes : avec une seule base suivie, ou si une base du réseau local
arrive encore pendant une coupure d'internet, la coupure compte contre la base. La minute ou deux qui précèdent
l'ouverture de l'alerte `caster:down` peuvent aussi compter. À l'inverse, si toutes les autres
bases suivies sont déjà en panne, une vraie panne de la dernière donne « ne peut pas juger ».

« Non contrôlé » ne change pas le verdict, mais le rapport le dit : le PPP est éteint pour la base, ou elle n'a
pas de position de référence. Une base peut donc être « réussie » sans contrôle de position.

## 5. Quelles bases

Les bases du contrôle qualité : bases du hub, et bases distantes dont le suivi est allumé. Les autres sont comptées
« sans contrôle qualité ». Une base en quarantaine n'est plus contrôlée : une journée entière de quarantaine donne
« ne peut pas juger » ; une panne prouvée avant la quarantaine, le même jour, reste un échec.
Les bases archivées n'ont pas de rapport.

## 6. Ce qui est gardé

Table `base_quality_daily`, une ligne par base et par jour. Un rapport écrit **ne change plus** et garde les
seuils du jour où il a été calculé. Il contient des mesures de bases seulement : ni compte, ni rover. Il part
avec sa base, et au plafond de conservation (182 jours au plus), même quand les rapports sont éteints.

## 7. Limites

- La latence est la moyenne de chaque fenêtre de 10 s, la mesure la plus fine que le hub garde.
- Le multitrajet est la moyenne quadratique de l'heure, constellation par constellation ; c'est la pire
  constellation de la pire heure qui juge.
- Les seuils IGS sont faits pour une journée. Les appliquer à chaque heure est plus sévère.
- Un flux qui n'envoie ses données que toutes les 30 s a des fenêtres de 10 s vides : son critère « flux »
  échouera toujours.
- Le PDOP n'est pas dans le rapport : le hub ne le mesure pas aujourd'hui.
- Position calculée : seules comptent les solutions PPP fixées dont l'incertitude verticale (`sigma_u`) est sous
  0,05 m, le même filtre que la surveillance. Une heure de solutions moins précises est « non mesurée ».
- Les 95 % servent surtout aux signaux et au PPP (une heure manquante au plus sur 24). À la minute, la règle des
  5 et 15 minutes est plus stricte : 15 minutes non mesurées, soit 1 % du jour, empêchent déjà « réussi ».
- Si une base est en erreur pendant le calcul, les autres ont leur rapport ; elle est reprise à l'heure suivante et
  l'erreur est au journal.
- Les nombres propres au rapport (5 et 15 minutes, 95 %, 40 s, 30 minutes, 10 minutes) sont des choix de départ. Ils
  n'ont pas été réglés ni validés sur de vraies journées.
