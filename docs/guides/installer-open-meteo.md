# Installer et mettre en service Open-Meteo

**Fonction facultative, éteinte par défaut.** Rien ne part vers Open-Meteo tant que vous n'avez
pas fait les étapes de ce guide.

> **À lire d'abord.** L'écran Vigie n'a **pas encore de carte pour ce réglage**. Sa page
> **Système › Données**, groupe « Météo GNSS », porte quatre autres réglages (SINEX-TRO, contrôle
> EPN, ROTI et Kp), pas Open-Meteo. Aujourd'hui, Open-Meteo se règle donc **par l'API du hub**,
> avec les commandes de ce guide. De même, aucun écran n'affiche encore les valeurs reçues : on
> les lit par l'API (voir « Vérifier que ça marche »).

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
| **B. Serveur Open-Meteo local** | vous ne voulez envoyer aucune position à l'extérieur, ou vous voulez beaucoup d'appels | un serveur (jamais un Raspberry Pi), environ 1 Go de mémoire réservée, quelques centaines de Mo de disque |

## Licence et mention obligatoire

- **Données** d'Open-Meteo : licence **CC BY 4.0**. Si vous montrez ou republiez ces valeurs,
  vous devez écrire la mention **« Weather data by Open-Meteo.com »** avec un lien vers
  <https://open-meteo.com/>. Le hub joint cette mention à chaque valeur qu'il rend.
- **Offre en ligne gratuite** : sans clé, **réservée à l'usage non commercial**. Pour un usage
  commercial, Open-Meteo vend une offre avec clé, sur un autre hôte
  (`customer-api.open-meteo.com`).
- **Logiciel** du serveur local : Open-Meteo, <https://github.com/open-meteo/open-meteo>,
  licence **AGPL-3.0**. Le hub emploie son image publiée, sans la modifier.
- Les conditions propres aux services météo d'origine (Météo-France, ECMWF…) n'ont pas été
  relues : à vérifier avant de publier des valeurs.

## Ce qu'il faut avant de commencer

- Un hub installé et qui marche (voir [les guides d'installation](README.md)).
- Un accès au serveur en ligne de commande, avec `curl`.
- Le nom et le mot de passe d'un compte **administrateur** du hub.
- Pour chaque base : son **propriétaire** doit pouvoir se connecter. Lui seul peut donner
  l'accord ; un administrateur ne peut que le retirer. La base doit être une base du hub, non
  archivée, et sa position doit être connue.
- Forme A : le hub doit pouvoir sortir sur internet.
- Forme B : un vrai serveur. L'option n'est pas prévue pour un Raspberry Pi.

Dans les commandes, `http://127.0.0.1` est l'adresse de l'administration du hub **vue depuis le
serveur lui-même** (réglage `HUB_HTTP_BIND`). Sur un serveur loué installé avec `--vps`, c'est
`http://127.0.0.1:8080`.

## Forme A : Open-Meteo en ligne

1. **Connectez-vous à l'API.** Remplacez le mot de passe par le vôtre :

   ```sh
   curl -s -X POST http://127.0.0.1/api/v1/auth/login \
     -H 'Content-Type: application/json' \
     -d '{"username":"admin","password":"VOTRE_MOT_DE_PASSE"}'
   ```

   La réponse contient `"token"`. Si votre compte a la double authentification, ajoutez le code
   du moment : `"totp":"123456"`. Cette commande reste dans l'historique du terminal : effacez-la
   ensuite.

2. **Gardez le jeton** dans une variable (il vaut 12 heures) :

   ```sh
   JETON='collez ici la valeur de token'
   ```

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

4. **Faites donner l'accord par le propriétaire de chaque base.** Il se connecte comme à
   l'étape 1 avec son propre compte, puis, pour sa base (ici `BASE1`) :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/bases/BASE1/meteo/accord \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":true}'
   ```

5. **Demandez une première lecture** (voir « Vérifier que ça marche »). Le hub n'interroge
   Open-Meteo que lorsqu'on lui demande les valeurs d'une base : il n'y a pas encore de lecture
   en tâche de fond.

**Les réglages laissés à leur valeur par défaut** (à changer dans la même commande que
l'étape 3, si besoin) :

| Champ de l'API | Défaut | Ce que c'est |
| --- | --- | --- |
| `grid_deg` | `0.1` | taille de la case, en degrés (de 0,01 à 1) ; plus fin = plus de cases, donc plus d'appels |
| `refresh_s` | `3600` | une case n'est pas relue avant ce délai, en secondes |
| `max_age_s` | `10800` | au-delà de cet âge (3 heures), une valeur n'est plus montrée |
| `retention_days` | `31` | jours de conservation |
| `timeout_s` | `20` | durée maximale d'un appel, en secondes |
| `quota_alert_pct` | `80` | alerte quand ce pourcentage du quota du jour est atteint |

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
   | `OPEN_METEO_MODELS` | `meteofrance_arome_france0025,ecmwf_ifs025` | modèles téléchargés |
   | `OPEN_METEO_BBOX` | `41,-6,52,10` | zone « lat1,lon1,lat2,lon2 » (monde entier : `-90,-180,90,180`) |
   | `OPEN_METEO_PAST_DAYS` | `3` | jours passés gardés à jour |
   | `OPEN_METEO_SYNC_MINUTES` | `5` | minutes entre deux vérifications |
   | `OPEN_METEO_KEEP_DAYS` | `7` | jours gardés sur le disque (plus que `OPEN_METEO_PAST_DAYS` + 2) |
   | `OPEN_METEO_MEMORY` | `1g` | mémoire maximale du serveur |
   | `OPEN_METEO_CPUS` | `1` | processeurs du serveur |

3. **Démarrez** :

   ```sh
   docker compose up -d
   ```

   Trois services apparaissent : `open-meteo` (le serveur), `open-meteo-sync` (la mise à jour
   des données) et `open-meteo-nettoyage` (l'effacement des vieux fichiers).

4. **Attendez la fin de la première synchronisation.** Regardez le journal :

   ```sh
   docker compose logs open-meteo-sync
   ```

   La ligne « Repeat in 5 minutes » marque la fin d'un tour.

5. **Connectez-vous à l'API** : étapes 1 et 2 de la forme A.

6. **Enregistrez le réglage et allumez**, avec l'adresse du serveur local :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":true,"active_modules":["open-meteo"],"modules":{"open-meteo":{"url":"http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,temperature_2m,relative_humidity_2m&past_hours=3&forecast_hours=1&models=meteofrance_arome_france0025","key_mode":"none","rate_per_min":60,"daily_quota":2000}}}'
   ```

   - **Gardez toujours `models=`, avec un seul modèle.** Sans lui, toutes les valeurs reviennent
     vides.
   - Hors de France métropolitaine, écrivez `models=ecmwf_ifs025`.
   - L'adresse demande `surface_pressure` alors que la synchronisation télécharge
     `pressure_msl` : c'est normal, le serveur calcule l'une à partir de l'autre.
   - Le débit et le quota peuvent monter (ici 60 par minute et 2 000 par jour) : ils ne
     protègent plus que votre propre serveur.

7. **Faites donner l'accord par le propriétaire de chaque base** : étape 4 de la forme A.

8. **Facultatif : faites surveiller la synchronisation par le hub.** Ajoutez au module
   `"local_run_check":true` (éteint par défaut). Le hub lit alors l'heure de la dernière
   exécution du modèle sur le serveur local et prévient quand elle est trop ancienne.
   `"max_run_age_s":0` laisse le seuil automatique (deux fois l'intervalle de publication du
   modèle). Ce réglage est refusé avec l'adresse du service en ligne.

Le relief (facultatif), les modèles conseillés, la place sur le disque et la mise à jour du
logiciel sont détaillés dans
[`docs/exploitation/meteo-serveur-local.md`](../exploitation/meteo-serveur-local.md).

## Vérifier que ça marche

1. **Un appel d'essai**, sans rien ranger (administrateur ; il compte dans le quota) :

   ```sh
   curl -s -X POST http://127.0.0.1/api/v1/meteo/sources/open-meteo/essai \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"lat":48.9,"lon":2.3}'
   ```

   Bon signe : `"result":"ok"` et un bloc `"observation"` avec des valeurs.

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

   À regarder : `state` (`ok` quand tout va bien), `calls_today` et `daily_quota`,
   `last_data_age_s` (âge de la dernière bonne réponse, en secondes), `last_error`.

4. **Serveur local seulement** : les trois services doivent être en marche.

   ```sh
   docker compose ps
   ```

## Éteindre

1. **Dans le hub** (cela **efface toutes les valeurs gardées**) :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":false}'
   ```

2. **Pour une seule base**, retirez son accord (son propriétaire, ou un administrateur) :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/bases/BASE1/meteo/accord \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"enabled":false}'
   ```

3. **Serveur local** : retirez `meteo` de `COMPOSE_PROFILES` dans `.env`, puis :

   ```sh
   docker compose up -d --remove-orphans
   ```

4. **Pour rendre la place sur le disque** (`<projet>` est le nom de votre projet Docker
   Compose) :

   ```sh
   docker volume rm <projet>_open-meteo-data
   ```

## En cas de problème

| Ce que vous voyez | Ce que ça veut dire | Quoi faire |
| --- | --- | --- |
| `reason` : « sources météo éteintes » | l'interrupteur général est éteint | forme A, étape 3 |
| `reason` : « aucun module choisi » | `active_modules` est vide | forme A, étape 3 |
| `reason` : « pas d'accord pour cette base » | le propriétaire n'a pas donné son accord | forme A, étape 4 |
| `reason` : « position de la base inconnue » | la base n'a pas de position | renseignez la position de la base |
| `reason` : « adresse du module non réglée » | `url` est vide | forme A, étape 3 |
| `reason` : « valeur plus vieille que l'âge maximal » | la dernière valeur a plus de 3 heures | regardez l'état du module |
| L'enregistrement est refusé | adresse sans `{lat}` et `{lon}`, clé dans l'adresse, ou allumage sans adresse | corrigez l'adresse |
| Refus en donnant l'accord | vous n'êtes pas le propriétaire de la base | c'est à lui de le faire |
| `state` : `suspendue` | le service a répondu 401 ou 403 ; le hub s'arrête au premier refus | corrigez le réglage, puis renvoyez-le avec `"resume_module":"open-meteo"` |
| `state` : `quota` | le quota du jour est atteint | attendez le lendemain (jour UTC), ou montez `daily_quota` |
| `state` : `panne` | le service ne répond pas ; le hub attend de plus en plus (de 60 secondes à 1 heure) | vérifiez l'accès à internet, ou le serveur local |
| `state` : `rejet_source` | le service refuse la demande (erreur 400) : modèle ou variable inconnus, position hors de la grille, modèle pas encore synchronisé | vérifiez `models=` et la zone |
| `state` : `execution_ancienne` | serveur local : la synchronisation semble arrêtée | `docker compose logs open-meteo-sync` |
| Serveur local : valeurs vides | pas de `models=`, ou position hors de la zone synchronisée | forme B, étapes 2 et 6 |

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
  machines ARM64, les modèles autres qu'AROME et ECMWF.
- **Aucun écran** : ni réglage, ni affichage des valeurs dans Vigie.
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
