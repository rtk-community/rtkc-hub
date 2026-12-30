# Hub C : les principaux seuils d'alerte sur une page, et une deuxième personne prévenue

Propre au hub C (le hub Rust répond 404). **L'escalade est éteinte d'origine** ; tant qu'elle l'est,
rien ne change dans les envois d'alertes. Code : `c/rtkc-hub/src/alertes_seuils.c` (table des seuils),
`src/alertes_escalade.c` (réglage, règle, texte), `src/alertes_escalade_db.c` (base et envoi, dans
`mh-poller`), `src/routes_alertes_seuils.c` (routes) ; page Vigie « Alertes › Seuils et escalade »
(`vigie/alertes-seuils.html`). Essais : `make alertes-seuils-check`, `make vigie-alertes-seuils-check`,
`make essai-alertes-escalade`.

## 1. La page des seuils

Elle réunit les principaux seuils que le hub applique déjà. Elle n'en ajoute aucun et n'en change aucun.

| Seuils | D'où viennent les valeurs | Se règlent |
|---|---|---|
| Surveillance des bases (mouvement, persistance) | `/api/v1/watch` | sur la page, opérateur |
| Écart de la position PPP | `/api/v1/ppp` | sur la page, opérateur ; relance le calcul PPP |
| Flux : base muette, latence, position annoncée | `ALERT_SILENT_AFTER_S`, `ALERT_LATENCY_MS`, `ALERT_POSITION_M` | fichier `.env`, puis redémarrage |
| Rovers de contrôle | `SERVICE_PROBE_FIRST_FRAME_MS`, `_LATENCY_MS`, `_MIN_SATS`, `_RAISE_AFTER`, `_RESOLVE_AFTER` | fichier `.env`, puis redémarrage |
| Trames rejetées, score santé, écart entre bases d'un même banc, station hors ligne, désaccord RTK et PPP, saut mesuré en RTK, position adoptée non diffusée, problème commun à une part des bases, caster injoignable, relais sans compte rendu, Ginan silencieux, température, disque, mémoire, certificat, contrôle qualité arrêté | valeurs fixes du programme | non |
| Sauvegarde hors machine trop ancienne | 72 h d'origine | `BACKUP_OFFSITE_MAX_HOURS` dans `backup.conf` du serveur ; la page montre la valeur d'origine, pas ce réglage |

Pour un seuil du fichier `.env`, la page dit la variable, la valeur en vigueur et son état : valeur
d'origine, réglé, hors bornes (ramené à la borne) ou illisible. Une variable présente mais égale à la valeur
d'origine est dite « valeur d'origine » (`docker-compose.yml` les donne toutes). « Source muette », réglée sur la page
Caster, remplace `ALERT_SILENT_AFTER_S` pour les bases du hub : la page la montre quand elle est réglée.

La table recopie des valeurs écrites ailleurs dans le programme :
`tools/essai_alertes_seuils_table.py` relit ces endroits et échoue au moindre écart.

La page ne montre pas tout. N'y sont pas (liste faite en relisant les endroits du programme qui lèvent une
alerte) :

- le diagnostic des bases, réseau et matériel (`src/watch.c`), la règle « muette 30 min » (page Modération)
  et la correction automatique de position (même page : ce n'est pas un seuil d'alerte) ;
- les flux en double, les sondes VBS sans données, la durée et le nombre de mesures d'un saut RTK, le
  nombre minimal de bases d'un problème commun (2) ;
- les corrections SSR (bascule de source, publication) et le PPP sans solution ;
- OSNMA (état envoyé par la Station) ;
- les mises à jour de récepteurs sans suite (30 min), les appairages et inscriptions ;
- les connexions refusées, la vie privée (durées de conservation), les sources hors tunnel VPN ;
- la répartition DNS ; les conteneurs arrêtés, le bridage du processeur, la santé des disques ;
- les seuils des sources météo.

## 2. L'escalade

Une alerte est signalée à la deuxième personne quand toutes ces conditions sont vraies :

- l'escalade est allumée ;
- l'alerte est ouverte et personne ne l'a acquittée (bouton de la page « Alertes ») ;
- elle est critique, ou aussi « avertissement » si l'administrateur l'a choisi ; jamais « information » ;
- elle est ouverte depuis le délai réglé (30 minutes d'origine, de 5 à 1440) ;
- elle n'a pas encore été signalée à ce niveau.

**Une alerte qui passe d'avertissement à critique** repart de zéro : le délai compte depuis ce passage, et
l'acquittement donné à l'avertissement est retiré. L'alerte redevient à acquitter dans la page « Alertes » et
à voir dans la page « À faire » : avoir vu un avertissement n'est pas avoir répondu à une alerte critique.
L'acquittement est retiré que l'escalade soit allumée ou éteinte ; le Rust, lui, le gardait. Si l'alerte
avait déjà été signalée comme avertissement, elle l'est une deuxième fois. De même pour une « information »
devenue avertissement, quand les avertissements sont concernés. Le message dit alors les deux durées
(« critique depuis 31 min, ouverte depuis 151 min »).

Un message réunit toutes les alertes dues : il en détaille 10, les critiques d'abord, et compte les
autres. Il part un message au plus toutes les 5 minutes, même si tout le réseau tombe d'un coup ou si le hub
redémarre. Si aucun
envoi ne réussit, les alertes ne sont pas marquées et le hub réessaie 5 minutes plus tard. Un canal
réussi suffit : si le webhook passe et que le courriel échoue, le courriel n'est pas renvoyé.

Limites à connaître :

- après un envoi manqué suivi d'un redémarrage du hub, le nouvel essai part tout de suite (seuls les messages
  réussis sont notés) ;
- à l'allumage, les alertes déjà ouvertes depuis plus que le délai sont signalées tout de suite ;
- le passage à critique n'est noté que si l'escalade est allumée à ce moment-là : pour une alerte montée
  avant l'allumage, le délai compte depuis l'ouverture ;
- la deuxième personne n'est pas prévenue de la fin de l'alerte ;
- le hub ne sait pas si la première personne a lu le message : seul l'acquittement compte ;
- si `mh-poller` est arrêté, rien ne part, comme pour les autres envois.

### L'allumer

Page « Alertes › Seuils et escalade », compte administrateur : donner un courriel (il faut `SMTP_URL` et
`SMTP_FROM`) ou un webhook, puis cliquer sur l'interrupteur. Le webhook reçoit en JSON
`{"text", "escalation": true, "alerts", "delay_min"}`. Il ne peut viser qu'une adresse publique, en
`https://`, pour que le texte des alertes ne parte pas en clair. Avec `ALERT_WEBHOOK_PRIVE=1` dans `.env`
(passerelle sur le réseau de l'exploitant), une adresse privée et `http://` sont aussi acceptés.

Le courriel est contrôlé comme au moment de l'envoi : une adresse que le hub ne saurait pas envoyer (lettre
accentuée, virgule, deux points de suite…) est refusée tout de suite, au lieu d'être gardée sans effet.

### Données gardées

Le courriel et le webhook sont dans la table `settings` (clé `alertes:escalade`), rendus au seul
administrateur ; prévenir la personne que son adresse y est. Les vider les efface. La table
`alert_escalations` (migration 0189) garde l'alerte, la date, le niveau et le canal, ni adresse ni contenu ;
`alert_level_rises` garde l'alerte et la date de son dernier passage à un niveau plus haut. Leurs lignes
partent avec l'alerte, et rien n'y est écrit tant que l'escalade est éteinte. Le journal de modération note l'allumage, l'extinction et les changements,
sans adresse (`alert_escalation_on`, `_off`, `_set`).
