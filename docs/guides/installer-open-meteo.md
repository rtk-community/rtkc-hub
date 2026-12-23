# Installer et mettre en service Open-Meteo

**Fonction facultative, éteinte par défaut.** Rien ne part vers Open-Meteo tant que vous n'avez
pas fait les étapes de ce guide.

> **À lire d'abord.** L'écran Vigie n'a **pas encore de carte pour ce réglage**. Sa page
> **Système › Données**, groupe « Météo GNSS », porte quatre autres réglages (SINEX-TRO, contrôle
> EPN, ROTI et Kp), pas Open-Meteo. Aujourd'hui, Open-Meteo se règle donc **par l'API du hub**,
> avec les commandes de ce guide. De même, aucun écran n'affiche encore les valeurs reçues : on
> les lit par l'API (voir « Vérifier que ça marche »).

## Les mots de ce guide

- **API** : les adresses du hub qu'on appelle en ligne de commande, sans passer par l'écran.
- **Jeton** : un code provisoire reçu à la connexion, à joindre à chaque commande.
- **JSON** : la façon d'écrire les réglages envoyés au hub, entre accolades (`{"nom":valeur}`).
- **Profil** : un mot écrit dans `.env` qui dit à Docker de lancer un service facultatif.
- **Jour UTC** : le jour change à minuit en temps universel, soit 1 h ou 2 h du matin en France.
- **ARM64** : la famille de processeurs des Raspberry Pi.

## À quoi ça sert

Open-Meteo est un service météo. Le hub peut lui demander, pour l'endroit où se trouve une base,
la **pression**, la **température** et l'**humidité** de l'air. Ces valeurs aident à estimer la
part « sèche » du retard que l'atmosphère impose aux signaux des satellites.

À savoir :

- la pression rendue est la sortie d'un **modèle de prévision**, pas une mesure ;
- le hub n'envoie que le centre d'une **case de grille** (0,1° par défaut), jamais la position
  exacte de la base, ni sa hauteur, ni son nom ;
- une base n'est interrogée que si **son propriétaire a donné son accord**.

Il y a **deux formes** :

| Forme | Pour qui | Ce que ça demande |
| --- | --- | --- |
| **A. Open-Meteo en ligne** (la plus simple) | usage non commercial, hub qui accède à internet | rien à installer |
| **B. Serveur Open-Meteo local** | vous ne voulez envoyer aucune position à l'extérieur, ou vous voulez beaucoup d'appels | un serveur (jamais un Raspberry Pi), une mémoire plafonnée à 1 Go pour le serveur et 512 Mo pour la synchronisation (environ 60 Mo et 110 Mo mesurés hors Docker), quelques centaines de Mo de disque |

## Licence et mention obligatoire

- **Données** d'Open-Meteo : licence **CC BY 4.0**. Si vous montrez ou republiez ces valeurs,
  vous devez écrire la mention **« Weather data by Open-Meteo.com »** avec un lien vers
  <https://open-meteo.com/>. Le hub joint cette mention à chaque valeur qu'il rend.
- **Offre en ligne gratuite** : sans clé, **réservée à l'usage non commercial**. Pour un usage
  commercial, Open-Meteo vend une offre avec clé, sur un autre hôte
  (`customer-api.open-meteo.com`).
- **Logiciel** du serveur local : Open-Meteo, <https://github.com/open-meteo/open-meteo>,
  licence **AGPL-3.0**. Le hub emploie son image publiée, sans la modifier.
- Les conditions propres au service météo d'origine (le centre européen ECMWF pour le modèle du
  serveur local) n'ont pas été relues : à vérifier avant de publier des valeurs.

## Ce qu'il faut avant de commencer

- Un hub installé et qui marche (voir [les guides d'installation](README.md)).
- Un accès au serveur en ligne de commande, avec `curl`.
- Le nom et le mot de passe d'un compte **administrateur** du hub.
- Pour chaque base : son **propriétaire** doit pouvoir se connecter. Lui seul peut donner
  l'accord ; un administrateur ne peut que le retirer. La base doit être une base du hub, non
  archivée, et sa position doit être connue. Le propriétaire a besoin de `curl` sur son propre
  ordinateur et d'un accès à l'adresse de Vigie : aucun écran ne permet encore de donner
  l'accord.
- Forme A : le hub doit pouvoir sortir sur internet.
- Forme B : un vrai serveur. L'option n'est pas prévue pour un Raspberry Pi.

Dans les commandes, `http://127.0.0.1` est l'adresse de l'administration du hub **vue depuis le
serveur lui-même** (réglage `HUB_HTTP_BIND`). Sur un serveur loué installé avec `--vps`, c'est
`http://127.0.0.1:8080`.

## Forme A : Open-Meteo en ligne

1. **Connectez-vous à l'API.** Remplacez `admin` par votre nom de compte et
   `VOTRE_MOT_DE_PASSE` par votre mot de passe :

   ```sh
   curl -s -X POST http://127.0.0.1/api/v1/auth/login \
     -H 'Content-Type: application/json' \
     -d '{"username":"admin","password":"VOTRE_MOT_DE_PASSE"}'
   ```

   Si votre compte a la double authentification, ajoutez le code du moment (ici `123456`) :

   ```sh
   curl -s -X POST http://127.0.0.1/api/v1/auth/login \
     -H 'Content-Type: application/json' \
     -d '{"username":"admin","password":"VOTRE_MOT_DE_PASSE","totp":"123456"}'
   ```

   La réponse contient le jeton, sous cette forme (le vrai est bien plus long) :

   ```
   {"token":"eyJ..."}
   ```

   Cette commande, avec votre mot de passe, reste dans l'historique du terminal. Quand vous
   avez fini, effacez l'historique de la session avec `history -c`.

2. **Gardez le jeton** dans une variable. Copiez ce qui est entre les guillemets après
   `token`, sans les guillemets :

   ```sh
   JETON='collez ici la valeur de token'
   ```

   Le jeton vaut 12 heures. Si une commande répond 401, il a expiré : refaites les étapes 1
   et 2.

3. **Enregistrez le réglage et allumez.** Une seule commande :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":true,"active_modules":["open-meteo"],"modules":{"open-meteo":{"url":"https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,temperature_2m,relative_humidity_2m&past_hours=3&forecast_hours=1","key_mode":"none","rate_per_min":1,"daily_quota":24}}}'
   ```

   Ce que vous venez de régler :

   | Champ de l'API | Valeur saisie | Ce que c'est |
   | --- | --- | --- |
   | `enabled` | `true` | l'interrupteur général (éteint par défaut) |
   | `active_modules` | `["open-meteo"]` | le module choisi ; un seul à la fois |
   | `url` | l'adresse ci-dessus | l'adresse du service ; `{lat}` et `{lon}` sont remplacés par le centre de la case |
   | `key_mode` | `"none"` | aucune clé : offre gratuite |
   | `rate_per_min` | `1` | appels par minute au plus (valeur par défaut) |
   | `daily_quota` | `24` | appels par jour au plus (valeur par défaut) |

   Écrivez `{lat}` et `{lon}` tels quels. Ne mettez jamais de clé dans l'adresse : le hub la
   refuse.

4. **Faites donner l'accord par le propriétaire de chaque base.** Le propriétaire lance ces
   commandes depuis son propre ordinateur. Il remplace `https://hub.exemple.org` par l'adresse
   qu'il tape d'habitude pour ouvrir Vigie. Il se connecte avec son propre compte :

   ```sh
   curl -s -X POST https://hub.exemple.org/api/v1/auth/login \
     -H 'Content-Type: application/json' \
     -d '{"username":"NOM_DU_PROPRIETAIRE","password":"SON_MOT_DE_PASSE"}'
   ```

   Il garde son jeton dans une variable à part :

   ```sh
   JETON_PROPRIO='collez ici la valeur de token'
   ```

   Puis il donne l'accord pour sa base (ici `BASE1`) :

   ```sh
   curl -s -X PUT https://hub.exemple.org/api/v1/bases/BASE1/meteo/accord \
     -H "Authorization: Bearer $JETON_PROPRIO" -H 'Content-Type: application/json' \
     -d '{"enabled":true}'
   ```

   Si la base est inscrite à votre propre compte d'administrateur, vous pouvez donner l'accord
   vous-même, sur le serveur, avec `http://127.0.0.1` et `$JETON`.

   Les autres commandes de ce guide se lancent avec le jeton de l'administrateur (`$JETON`). Un
   compte de rôle propriétaire y reçoit un refus (403) : il ne peut pas lire lui-même les
   valeurs de sa base.

5. **Demandez une première lecture** (voir « Vérifier que ça marche »). Le hub n'interroge
   Open-Meteo que lorsqu'on lui demande les valeurs d'une base : il n'y a pas encore de lecture
   en tâche de fond.

**Les réglages laissés à leur valeur par défaut** (à changer si besoin, voir la commande sous
le tableau) :

| Champ de l'API | Défaut | Ce que c'est |
| --- | --- | --- |
| `grid_deg` | `0.1` | taille de la case, en degrés (de 0,01 à 1) ; plus fin = plus de cases, donc plus d'appels |
| `refresh_s` | `3600` | une case n'est pas relue avant ce délai, en secondes |
| `max_age_s` | `10800` | au-delà de cet âge (3 heures), une valeur n'est plus montrée |
| `retention_days` | `31` | jours de conservation |
| `timeout_s` | `20` | durée maximale d'un appel, en secondes |
| `quota_alert_pct` | `80` | alerte quand ce pourcentage du quota du jour est atteint |

Les réglages de ce tableau se mettent au premier niveau. `url`, `key_mode`, `rate_per_min`,
`daily_quota` et `local_run_check` se mettent dans `modules` › `open-meteo`. Un champ mal placé
est refusé. On peut n'envoyer que ce qu'on change : les champs absents gardent leur valeur.

Exemple au premier niveau, une relecture toutes les deux heures :

```sh
curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
  -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
  -d '{"refresh_s":7200}'
```

Exemple dans le module, un quota de 96 appels par jour :

```sh
curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
  -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
  -d '{"modules":{"open-meteo":{"daily_quota":96}}}'
```

**Attention : changer `grid_deg` efface toutes les valeurs gardées.**

Avec 24 appels par jour et une relecture toutes les heures, le quota par défaut couvre **une
seule case**. Si vos bases occupent plusieurs cases, montez `daily_quota`. L'offre gratuite
annonce 600 appels par minute, 5 000 par heure et 10 000 par jour.

## Forme B : serveur Open-Meteo local

Le serveur local tourne dans Docker, à côté du hub. Il n'a aucun port publié : seul le hub
l'interroge, sur un réseau interne. Un seul des trois services sort sur internet, pour
télécharger les données ouvertes d'Open-Meteo.

Les commandes se lancent dans le dossier du dépôt (celui qui contient `docker-compose.yml` et
`.env`).

1. **Ouvrez le fichier `.env`** et ajoutez `meteo` à la ligne `COMPOSE_PROFILES` :

   ```
   COMPOSE_PROFILES=meteo
   ```

   Si la ligne contient déjà un profil, séparez par une virgule (par exemple `vbs,meteo`).

2. **Réglez la zone si vous n'êtes pas en France métropolitaine.** Dans `.env` :

   | Variable | Défaut | Ce que c'est |
   | --- | --- | --- |
   | `OPEN_METEO_MODELS` | `ecmwf_ifs025` | modèle téléchargé |
   | `OPEN_METEO_BBOX` | `41,-6,52,10` | zone « lat1,lon1,lat2,lon2 » (monde entier : `-90,-180,90,180`) |
   | `OPEN_METEO_PAST_DAYS` | `3` | jours passés gardés à jour |
   | `OPEN_METEO_SYNC_MINUTES` | `5` | minutes entre deux vérifications |
   | `OPEN_METEO_KEEP_DAYS` | `7` | jours gardés sur le disque (plus que `OPEN_METEO_PAST_DAYS` + 2) |
   | `OPEN_METEO_MEMORY` | `1g` | mémoire maximale du serveur |
   | `OPEN_METEO_CPUS` | `1` | processeurs du serveur |

   Le modèle d'origine, `ecmwf_ifs025`, est le modèle mondial du centre européen ECMWF. Sa
   maille est d'environ 25 km et il donne une valeur toutes les 3 heures : c'est plus grossier
   qu'un modèle régional. Ce que cette maille change pour la pression, la température et
   l'humidité d'une case n'a pas été mesuré. Ce n'est pas une mesure faite à la base.

   **N'ajoutez pas un modèle de Météo-France.** Ce hub n'en propose aucun, ni en ligne ni sur
   le serveur local. Si votre serveur local était déjà installé avec un tel modèle, retirez-le
   de `OPEN_METEO_MODELS` et mettez `models=ecmwf_ifs025` dans l'adresse réglée dans le hub
   (étape 6), au moment de la mise à jour : d'origine, le hub ne signale pas une adresse restée
   sur l'ancien modèle. Le détail est dans
   [`docs/exploitation/meteo-serveur-local.md`](../exploitation/meteo-serveur-local.md), § 3.

3. **Démarrez** :

   ```sh
   docker compose up -d
   ```

   Trois services apparaissent : `open-meteo` (le serveur), `open-meteo-sync` (la mise à jour
   des données) et `open-meteo-nettoyage` (l'effacement des vieux fichiers).

4. **Attendez la fin de la première synchronisation.** Sa durée avec le seul modèle d'origine
   n'a pas été mesurée ; lors d'un essai hors Docker fait avec deux modèles, elle avait pris
   26 secondes sur la zone par défaut. Pour savoir si elle est finie, faites les étapes 5
   et 6, puis lancez l'appel d'essai (« Vérifier que ça marche », étape 1) : tant qu'elle n'est
   pas finie, il ne rend pas `"result":"ok"` (en général `"result":"rejet_source"`).

   Le journal du service se lit avec `docker compose logs open-meteo-sync`. Il peut rester
   vide : ces services n'écrivent par défaut que les avertissements.

5. **Connectez-vous à l'API** : étapes 1 et 2 de la forme A.

6. **Enregistrez le réglage et allumez**, avec l'adresse du serveur local :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":true,"active_modules":["open-meteo"],"modules":{"open-meteo":{"url":"http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,temperature_2m,relative_humidity_2m&past_hours=3&forecast_hours=1&models=ecmwf_ifs025","key_mode":"none","rate_per_min":60,"daily_quota":2000}}}'
   ```

   - **Gardez toujours `models=`, avec un seul modèle.** Sans lui, toutes les valeurs reviennent
     vides.
   - Le modèle de l'adresse doit être un modèle téléchargé (`OPEN_METEO_MODELS`) : d'origine,
     `models=ecmwf_ifs025`. N'ajoutez pas un modèle de Météo-France.
   - L'adresse demande `surface_pressure` alors que la synchronisation télécharge
     `pressure_msl` : c'est normal, le serveur calcule l'une à partir de l'autre.
   - Le débit et le quota peuvent monter (ici 60 par minute et 2 000 par jour) : ils ne
     protègent plus que votre propre serveur.

7. **Faites donner l'accord par le propriétaire de chaque base** : étape 4 de la forme A.

8. **Facultatif : faites surveiller la synchronisation par le hub** (éteint par défaut) :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"modules":{"open-meteo":{"local_run_check":true}}}'
   ```

   Le hub lit alors l'heure de la dernière exécution du modèle sur le serveur local et prévient
   quand elle est trop ancienne. Le seuil est automatique tant que `max_run_age_s` vaut `0`
   (deux fois l'intervalle de publication du modèle). Ce réglage est refusé avec l'adresse du
   service en ligne.

Le relief (facultatif), les modèles conseillés, la place sur le disque et la mise à jour du
logiciel sont détaillés dans
[`docs/exploitation/meteo-serveur-local.md`](../exploitation/meteo-serveur-local.md).

## Vérifier que ça marche

Ces commandes se lancent avec le jeton de l'administrateur (`$JETON`).

1. **Un appel d'essai**, sans rien ranger (administrateur ; il compte dans le quota) :

   ```sh
   curl -s -X POST http://127.0.0.1/api/v1/meteo/sources/open-meteo/essai \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"lat":48.9,"lon":2.3}'
   ```

   Bon signe : `"result":"ok"` et un bloc `"observation"` avec des valeurs.

   L'essai respecte l'accord des bases : sur une case où se trouve une base du hub, il est refusé
   (code 409, rien n'est envoyé) tant qu'aucune base de cette case n'a donné son accord. Essayez
   sur la position d'une base qui a donné son accord, ou sur une position sans base.

   **Attendez une minute avant l'étape 2** si `rate_per_min` vaut 1 (forme A) : le hub ne fait
   alors qu'un appel par minute, essai compris.

2. **Les valeurs d'une base.** C'est cet appel qui déclenche la lecture :

   ```sh
   curl -s -H "Authorization: Bearer $JETON" \
     'http://127.0.0.1/api/v1/bases/BASE1/meteo?days=1'
   ```

   Si rien n'est lu, le champ `reason` dit pourquoi (voir « En cas de problème »).

3. **L'état du module** :

   ```sh
   curl -s -H "Authorization: Bearer $JETON" \
     http://127.0.0.1/api/v1/meteo/sources/status
   ```

   À regarder : `state`, `calls_today` et `daily_quota`, `last_data_age_s` (âge de la dernière
   bonne réponse, en secondes), `last_error` et `next_call_in_s` (attente avant le prochain
   appel permis). `state` vaut `ok` juste après une bonne lecture, `en_attente` avant la
   première, et `perimee` quand la dernière a plus de 3 heures : c'est normal si personne n'a
   demandé de valeur depuis, car le hub ne lit que sur demande.

4. **Serveur local seulement** : les trois services doivent être en marche.

   ```sh
   docker compose ps
   ```

## Éteindre

1. **Dans le hub** (cela **efface toutes les valeurs gardées**, mais pas le compteur d'appels du
   jour ni une pause demandée par le service : rallumer ne permet pas d'appeler plus) :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":false}'
   ```

2. **Pour une seule base**, retirez son accord (son propriétaire, ou un administrateur). Ici,
   la commande de l'administrateur :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/bases/BASE1/meteo/accord \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":false}'
   ```

   Le propriétaire lance la même commande depuis son ordinateur, avec l'adresse de Vigie et
   `$JETON_PROPRIO` (forme A, étape 4).

3. **Serveur local** : arrêtez et retirez les trois services par leur nom, **tant que `meteo`
   est encore dans `COMPOSE_PROFILES`** :

   ```sh
   docker compose rm --stop --force open-meteo open-meteo-sync open-meteo-nettoyage
   ```

   Retirez ensuite `meteo` de `COMPOSE_PROFILES` dans `.env`. Vérifiez que les conteneurs ont
   disparu : la commande ci-dessous ne doit plus montrer aucune ligne.

   ```sh
   docker ps -a --filter name=open-meteo
   ```

   Retirer le profil ne suffit pas : `docker compose up -d --remove-orphans` ne retire pas ces
   services, car ils restent écrits dans `docker-compose.yml`.

4. **Pour rendre la place sur le disque**, trouvez le nom exact du volume :

   ```sh
   docker volume ls | grep open-meteo-data
   ```

   Puis effacez-le, en remplaçant `NOM_AFFICHE` par le nom affiché :

   ```sh
   docker volume rm NOM_AFFICHE
   ```

   Cela efface toutes les données météo téléchargées ; elles seront retéléchargées si vous
   rallumez le serveur local. La commande est refusée tant que les trois conteneurs n'ont pas
   été supprimés (étape 3).

## En cas de problème

| Ce que vous voyez | Ce que ça veut dire | Quoi faire |
| --- | --- | --- |
| `reason` : « sources météo éteintes » | l'interrupteur général est éteint | forme A, étape 3 |
| `reason` : « aucun module choisi » | `active_modules` est vide | forme A, étape 3 |
| `reason` : « pas d'accord pour cette base » | le propriétaire n'a pas donné son accord | forme A, étape 4 |
| `reason` : « position de la base inconnue » | la base n'a pas de position | renseignez la position de la base |
| `reason` : « adresse du module non réglée » | `url` est vide | forme A, étape 3 |
| `reason` : « valeur plus vieille que l'âge maximal » | la dernière valeur a plus de 3 heures | regardez l'état du module |
| `reason` : « aucune valeur reçue » | l'appel n'a pas été fait (débit d'un appel par minute, quota, pause demandée par le service après un 429, attente après une panne) ou il a échoué | attendez une minute et relancez ; regardez `last_error` et `next_call_in_s` dans l'état du module |
| Une commande répond 401 | le jeton a expiré (12 heures) | forme A, étapes 1 et 2 |
| Une commande répond 403 | le compte n'a pas le rôle qu'il faut (un propriétaire ne peut ni régler, ni essayer, ni lire les valeurs) | employez le jeton de l'administrateur |
| L'enregistrement est refusé | adresse sans `{lat}` et `{lon}`, clé dans l'adresse, ou allumage sans adresse | corrigez l'adresse |
| Refus en donnant l'accord | vous n'êtes pas le propriétaire de la base | c'est à lui de le faire |
| `state` : `suspendue` | le service a répondu 401 ou 403 ; le hub s'arrête au premier refus | corrigez le réglage, puis lancez la commande de reprise donnée sous ce tableau |
| `state` : `quota` | le quota du jour est atteint | attendez le lendemain (jour UTC), ou montez `daily_quota` |
| `state` : `en_attente` | aucun appel réussi pour l'instant | lancez la lecture d'une base |
| `state` : `perimee` | la dernière bonne réponse a plus de `max_age_s` ; normal si personne n'a demandé de valeur depuis | relancez la lecture d'une base |
| `state` : `limite` | le service a répondu 429 (trop d'appels) et demande d'attendre ; `limit_until` donne la fin de la pause (24 heures au plus) | attendez : éteindre, rallumer, changer un réglage ou « Reprendre » ne lève pas cette pause |
| Essai refusé (409) : « cette case contient une base qui n'a pas donné son accord » | l'essai ne contourne pas l'accord des bases | essayez sur une base d'accord ou sur une position sans base |
| `state` : `illisible` | l'état gardé du module ne se relit pas (abîmé, ou écrit par une autre version du hub) ; le hub n'appelle plus, faute de compteur fiable ; éteindre puis rallumer ne le répare pas | envoyez `{"resume_module": "open-meteo"}` au réglage (« Reprendre ») : le compteur du jour et la pause sont gardés s'ils sont encore lisibles, sinon le compteur repart de zéro |
| `state` : `panne` | le service ne répond pas, ou sa réponse est vide, illisible ou une erreur (5xx) ; le hub attend de plus en plus (de 60 secondes à 1 heure) | lisez `last_error` ; vérifiez l'accès à internet, ou le serveur local |
| `state` : `rejet_source` | le service refuse la demande (erreur 400) : modèle ou variable inconnus, position hors de la grille, modèle pas encore synchronisé | vérifiez `models=` et la zone |
| `state` : `execution_ancienne` | serveur local : la synchronisation semble arrêtée | `docker compose logs open-meteo-sync` |
| Serveur local : valeurs vides | pas de `models=`, ou position hors de la zone synchronisée ; l'état du module affiche alors `panne`, avec `last_error` « réponse sans aucune des grandeurs attendues » | forme B, étapes 2 et 6 |

La commande de reprise, après un état `suspendue` :

```sh
curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
  -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
  -d '{"resume_module":"open-meteo"}'
```

## Ce qui n'est pas encore prouvé

- **Les commandes `curl` et `docker compose` de ce guide n'ont pas été jouées pour l'écrire.**
  Elles viennent de la lecture du code et des essais automatiques du hub.
- **L'adresse du service en ligne.** Sa forme vient du texte d'aide du hub, qui dit lui-même
  que ces paramètres précis ne sont pas essayés. Trois appels réels ont été faits, sur la forme
  par défaut.
- **Le service en ligne près de ses limites** : réponse 429, prix des offres payantes.
- **L'offre payante avec clé** : jamais essayée. Le dépôt ne dit pas comment rendre le fichier de
  la clé lisible dans le conteneur du hub.
- **Le serveur local dans Docker** : les trois services n'ont pas été lancés pour de vrai. Les
  essais ont été faits avec le même logiciel hors Docker. Ne sont pas essayés non plus : le
  nettoyage, la reprise après une coupure, l'arrivée d'une nouvelle exécution de modèle, les
  machines ARM64, les modèles autres qu'`ecmwf_ifs025`.
- **Le serveur local avec le seul modèle d'origine** : la durée de la première synchronisation
  et la place prise sur le disque n'ont pas été mesurées avec `ecmwf_ifs025` seul. Les essais
  hors Docker ont lu ce modèle à côté d'un second, qui n'est plus proposé.
- **Aucun écran** : ni réglage, ni accord du propriétaire, ni affichage des valeurs dans Vigie.
- **L'arrêt du serveur local** (« Éteindre », étapes 3 et 4) n'est pas essayé.
- **Le journal de la synchronisation** : rien ne prouve que la ligne « Repeat in 5 minutes »,
  vue hors Docker, s'écrit encore avec le réglage `LOG_LEVEL` du hub (`warning`).
- **Pas de lecture en tâche de fond** : une valeur n'arrive que si on la demande.
- **L'usage des valeurs sur de vraies données** (correction d'altitude comprise) n'est pas
  essayé.

## Pour aller plus loin

- [Fonction : météo GNSS](fonction-meteo-gnss.md) : les quatre fonctions météo du hub, les
  protections et ce qui est envoyé.
- [`docs/exploitation/meteo-serveur-local.md`](../exploitation/meteo-serveur-local.md) : le
  serveur local en détail, avec ce qui a été mesuré.
- [Altitude et pression](meteo-altitude-ign.md) : la correction d'altitude.

Source : `c/rtkc-hub/src/routes_meteo_sources.c`, `meteo_sources.c`, `meteo_sources.h`,
`meteo_openmeteo.c`, `c/rtkc-hub/tools/essai_meteo_sources.py`, `docker-compose.yml`,
`.env.example`, `docs/api.md`.
