# Open-Meteo : la météo du hub

**Il n'y a rien à installer.** Le serveur météo est inclus dans le hub, pour le monde entier : l'installation et la
mise à jour le mettent en place. **La météo est éteinte d'origine.** Un administrateur l'allume d'un clic, à confirmer comme pour le VBS : pas d'adresse
à saisir, pas de ligne de commande, pas d'accord à demander.

## L'allumer

Dans Vigie, rubrique **Réseau › Météo et ionosphère**, panneau **Open-Meteo**, cliquez sur l'interrupteur, puis sur « Allumer » dans la fenêtre. Ce qui sort
du hub est écrit juste dessous (détail plus bas).

## Où regarder

Dans Vigie, rubrique **Réseau › Météo et ionosphère**. Une fois la météo allumée, le bandeau dit **« Météo : en
service »** et l'heure de la **dernière mise à jour**. Son interrupteur allume ou éteint l'ensemble de la page.

La météo d'une base (pression, température, humidité, courbes de sept jours) est dans sa **fiche**, onglet
**Qualité**, carte « Météo de cette base ». Il faut seulement que la base ait une **position**. L'équipe du hub la
voit (administrateur, opérateur) ; un propriétaire de base ne voit pas les valeurs.

| Ce que dit la page | Ce qu'il faut faire |
| --- | --- |
| « Première lecture en cours. » | rien : juste après l'allumage, elle prend quelques secondes |
| « Le serveur météo n'arrive pas à lire ses données sur internet. Nouvel essai automatique. » | vérifier l'accès du hub à internet ; la météo revient d'elle-même |
| « Le serveur météo ne répond pas. Nouvel essai automatique. Il n'est pas lancé d'office sur toutes les machines : voyez HUB_METEO… » | lire le paragraphe suivant, puis relancer la mise à jour |

**Le serveur météo n'est pas lancé partout.** La fin de l'installation et de chaque mise à jour le dit. Il est lancé
d'office sur un ordinateur x86-64 assez récent (instructions AVX2) avec 1,8 Go de mémoire au moins. Il ne l'est pas sur un
Raspberry Pi ni une autre machine ARM, parce qu'il n'y a pas encore été essayé. La ligne `HUB_METEO` du fichier `.env` change
cela, à la prochaine mise à jour (`sudo ./deploy/update.sh`) :

- `HUB_METEO=on` : le lancer quand même ;
- `HUB_METEO=off` : ne jamais le télécharger, et le retirer s'il est là.

À la première installation, ce choix se donne à la commande : `sudo HUB_METEO=off ./deploy/install.sh` (sous Windows,
`$env:HUB_METEO = 'off'` avant `install.ps1`). Pour arrêter tout le hub, ce serveur compris :
`docker compose --profile meteo-inclus down`.

Si son téléchargement échoue, le hub démarre quand même, et la prochaine mise à jour réessaie.

## À quoi ça sert

Ces valeurs aident à estimer la part « sèche » du retard que l'atmosphère impose aux signaux des satellites. La
pression est la sortie d'un **modèle de prévision** (le modèle mondial du centre européen ECMWF, une maille de
25 km environ), pas une mesure faite à la base. Ce que cette maille change pour la pression, la température et
l'humidité d'une case n'a pas été mesuré.

## Ce qui sort du hub

Tant que la météo n'a jamais été allumée, ce serveur ne contacte personne. Son programme, lui, est téléchargé sur `ghcr.io` à
l'installation.

Une fois allumée : **Aucune position n'est envoyée.** Le serveur météo calcule chaque valeur sur place. Pour cela il
télécharge des morceaux du fichier mondial du modèle, dans le dépôt de données ouvertes d'Open-Meteo, chez Amazon, aux
États-Unis (`openmeteo.s3.amazonaws.com`). Cet hébergeur voit l'adresse IP du hub et le morceau demandé : il peut en déduire
une bande de latitude d'environ 90 km ou plus, calculée d'après la taille des morceaux, pas mesurée.

C'est pourquoi l'accord des propriétaires n'est pas demandé avec ce serveur, réglé comme à l'origine. Les accords déjà donnés sont gardés et
ne servent que si le hub passe à un service extérieur.

**Éteindre** la météo efface les valeurs gardées et arrête les lectures demandées par le hub. Le serveur météo, lui,
continue de demander toutes les 10 secondes à l'hébergeur s'il répond, sans rien dire des bases. Pour l'arrêter aussi, sur
le serveur, dans le dossier du hub :

```sh
docker compose --profile meteo-inclus restart open-meteo
```

## Licence et mention obligatoire

- **Données** d'Open-Meteo : licence **CC BY 4.0**. Si vous montrez ou republiez ces valeurs, écrivez la mention
  **« Weather data by Open-Meteo.com »** avec un lien vers <https://open-meteo.com/>. Le hub la joint à ses valeurs.
- **Logiciel** : Open-Meteo, <https://github.com/open-meteo/open-meteo>, licence **AGPL-3.0**, employé sans
  modification.
- **Modèle** du centre européen ECMWF : ses [conditions](https://apps.ecmwf.int/datasets/licences/general/) demandent de
  le citer bien en vue, avec le lien vers la licence, et de dire si les valeurs ont été modifiées. Écrivez **« D'après des
  données et produits du Centre européen pour les prévisions météorologiques à moyen terme (ECMWF) »** (en anglais :
  « Based on data and products of the European Centre for Medium-Range Weather Forecasts (ECMWF) »). Le hub l'affiche
  avec chaque valeur.

## Une mise à jour depuis un ancien hub

- **Rien ne s'allume tout seul.** Une météo éteinte reste éteinte, même si elle n'avait jamais été réglée ; seule
  l'adresse du serveur inclus est déjà remplie. Une adresse à vous est gardée.
- Si vous aviez l'ancien serveur local allumé avec l'adresse du guide, il est remplacé par le serveur inclus, toujours
  allumé. Avec une adresse que vous aviez changée, l'accord de chaque propriétaire est maintenant exigé.
- Un ancien `.env` avec `COMPOSE_PROFILES=meteo` ou des lignes `OPEN_METEO_…` reste accepté : ces lignes n'ont plus
  d'effet, la mise à jour le signale, et elles peuvent être retirées.
- L'ancien serveur local laissait ses données dans un volume Docker qui ne sert plus. Pour rendre la place :
  `docker volume ls | grep open-meteo-data`, puis `docker volume rm` suivi du nom affiché.

## Employer un autre serveur (rare)

Le serveur du hub convient à tout le monde. Un autre choix n'a d'intérêt que si vous tenez à l'offre en ligne
d'Open-Meteo, ou à un serveur que vous gérez déjà.

> **Ce que cela change.** Le hub envoie alors à ce service une **position arrondie** : le centre d'une case de 0,1°
> (environ 11 km), jamais la position exacte, ni la hauteur, ni un nom. **L'accord de chaque propriétaire est alors
> exigé**, base par base. L'offre en ligne gratuite est **réservée à l'usage non commercial**. Rappelez cet envoi dans
> votre politique de confidentialité.

1. Panneau **Open-Meteo**, **« Avancé »**, champ **« Serveur météo »** : choisissez **« Autre adresse, dont l'offre en
   ligne »**. La page dit ce qui sera envoyé.
2. Donnez l'adresse, puis **« Enregistrer »**. Pour l'offre en ligne :

   ```
   https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,temperature_2m,relative_humidity_2m&past_hours=3&forecast_hours=1&models=dwd_icon_seamless
   ```

   - Écrivez `{lat}` et `{lon}` tels quels : le hub les remplace par le centre de la case.
   - Nommez toujours un modèle (`models=`). N'ajoutez pas un modèle de Météo-France.
   - Ne mettez jamais de clé dans l'adresse : le hub la refuse.
3. **Faites donner l'accord** : chaque propriétaire se connecte à Vigie et ouvre la page **Bases**. Le bandeau « La météo
   est proposée pour vos N bases » mène au choix, avec le point qui serait envoyé pour chaque base. Pour une seule base :
   sa fiche, onglet **Réglages et accès**, rangée **Météo de cette base**. Un administrateur peut retirer un accord, pas
   le donner à la place d'un autre.

Pour revenir au serveur du hub : même champ, **« Serveur du hub (d'origine) »**, puis « Enregistrer ».

**Les réglages d'un service extérieur** sont dans le même volet « Avancé » :

| À l'écran | Champ de l'API | Défaut | Ce que c'est |
| --- | --- | --- | --- |
| Appels par minute, au plus | `rate_per_min` | `1` | de 1 à 600 |
| Appels par jour, au plus | `daily_quota` | `24` | de 1 à 1 000 000 ; la page refuse plus de 9 600 avec le service en ligne (300 000 appels par mois) |
| Taille des cases (degrés) | `grid_deg` | `0.1` | de 0,01 à 1 ; plus fin = plus de cases, donc plus d'appels |
| Relecture d'une case (minutes) | `refresh_s` | 60 minutes | une case n'est pas relue avant ce délai |
| Âge maximal d'une valeur (minutes) | `max_age_s` | 180 minutes | au-delà, une valeur n'est plus montrée |
| Conservation (jours) | `retention_days` | `31` | jours de conservation |
| (pas encore à l'écran) | `timeout_s` | `20` | durée maximale d'un appel, en secondes |
| (pas encore à l'écran) | `quota_alert_pct` | `80` | alerte quand ce pourcentage du quota du jour est atteint |

Avec 24 appels par jour et une relecture toutes les heures, le quota couvre **une seule case**. Si vos bases occupent
plusieurs cases, montez « Appels par jour, au plus » ; l'offre gratuite annonce 600 appels par minute, 5 000 par heure et
10 000 par jour. Changer la taille des cases efface toutes les valeurs gardées. Avec le serveur du hub, ces deux limites
d'appels ne servent pas : le hub emploie les siennes (60 par minute, 5 000 par jour).

## Se connecter à l'API

Rarement utile : deux réglages d'un service extérieur n'ont pas d'écran.

1. **Connectez-vous.** Remplacez `admin` par votre nom de compte et `VOTRE_MOT_DE_PASSE` par
   votre mot de passe :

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

   Le jeton vaut 12 heures. Si une commande répond 401, il a expiré : refaites ces deux étapes.

   Exemple, un appel d'au plus 30 secondes :

   ```sh
   curl -s -X PUT http://127.0.0.1/api/v1/meteo/sources/settings \
     -H "Authorization: Bearer $JETON" -H 'Content-Type: application/json' \
     -d '{"timeout_s":30}'
   ```

## En cas de problème

À l'écran, chaque état a sa phrase dans le panneau Open-Meteo, et un bouton quand un geste existe. Le tableau donne les
noms de l'API (`reason` dans les valeurs d'une base, `state` dans l'état du module).

| Ce que vous voyez | Ce que ça veut dire | Quoi faire |
| --- | --- | --- |
| `reason` : « sources météo éteintes » | l'interrupteur est éteint | l'allumer |
| `reason` : « position de la base inconnue » | la base n'a pas de position | renseignez la position de la base |
| `reason` : « pas d'accord pour cette base » | service extérieur seulement : le propriétaire n'a pas donné son accord | c'est à lui de le donner |
| `state` : `panne` | le serveur ne répond pas, ou ne lit pas ses données ; nouvel essai automatique (dix minutes au plus d'attente avec le serveur du hub, une heure avec un service extérieur) | vérifiez l'accès à internet ; `docker compose --profile meteo-inclus ps open-meteo` dit si le serveur tourne |
| `state` : `perimee` | la dernière bonne réponse est ancienne | rien : une nouvelle lecture part d'elle-même |
| `state` : `illisible` | l'état gardé du module ne se relit pas | cliquez sur « Reprendre » |
| `state` : `suspendue` | le service extérieur a répondu 401 ou 403 ; le hub s'arrête au premier refus | corrigez le réglage, puis « Reprendre » |
| `state` : `quota` | le quota du jour est atteint | attendez minuit UTC, ou montez « Appels par jour, au plus » |
| `state` : `limite` | le service extérieur a répondu 429 et demande d'attendre (24 heures au plus) | attendez : la page dit la durée ; rien ne lève cette pause |
| `state` : `rejet_source` | le service extérieur refuse la demande (erreur 400) : modèle, variable ou position | vérifiez `models=` |
| Essai refusé (409) | service extérieur : le lieu est dans la case d'une base sans accord | essayez un autre lieu |

## Ce qui n'est pas encore prouvé

- **Le serveur météo dans Docker** : le même logiciel, dans la même version et avec les mêmes réglages, a été essayé avec
  le hub **hors Docker** (lecture à la demande des vraies données). Le conteneur lui-même n'a pas encore été lancé.
- **Raspberry Pi** : l'image existe pour ces processeurs ; elle n'y a pas été essayée, et n'y est pas lancée d'office.
- **L'offre en ligne** avec l'adresse ci-dessus (modèle `dwd_icon_seamless`), l'offre payante avec clé et la réponse 429
  n'ont pas été essayées pour de vrai.

## Pour aller plus loin

- [Fonction : météo GNSS](fonction-meteo-gnss.md) : les fonctions météo du hub et leurs protections.
- [Le serveur météo du hub en détail](../exploitation/meteo-serveur-local.md) : réseau, place, mémoire, mises à jour.
- [Altitude et pression](meteo-altitude-ign.md) : la correction d'altitude.

Source : `docker-compose.yml`, `deploy/serveur-meteo.sh`, `c/rtkc-hub/vigie/meteo.js`, `meteo-source.js`,
`c/rtkc-hub/src/meteo_sources.c`, `routes_meteo_sources.c`, `c/rtkc-hub/tools/essai_meteo_serveur_local.py`.
