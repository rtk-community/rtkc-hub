# Fonction : météo réelle de Météo-France (pression, température, humidité)

Le hub peut lire la **pression, la température et l'humidité mesurées** par les stations au sol de
**Météo-France**, et garder la valeur de la station voisine de chaque base. Cette pression sert à
mieux calculer la part « sèche » du retard de l'atmosphère sur les signaux GNSS.

**Éteint par défaut, et sans aucune adresse ni clé dans le code.** Rien n'est envoyé tant que
l'administrateur n'a pas choisi ce module, donné l'adresse et la clé, **et** que la base n'a pas
donné son accord (même règle que pour la source Open-Meteo, voir `docs/guides/fonction-meteo-gnss.md`).

**Important : à l'heure de cette fiche, le module est écrit et essayé, mais pas encore branché sur le
socle.** Il lui manque deux petits crochets (voir plus bas, « Ce qui reste à brancher »). Tant qu'ils
ne sont pas faits, le module apparaît dans la liste mais **refuse toute réponse** (aucune valeur n'est
jamais choisie au hasard).

## 1. Ce que le hub fait

1. Il demande à Météo-France **un seul fichier qui contient toutes les stations** de la dernière
   mesure disponible (une mesure toutes les 6 minutes). Une demande toutes les 6 minutes suffit.
2. Pour chaque base qui a donné son accord, il choisit **la station la plus proche** (à une distance
   limitée, 30 km par défaut) dont la **pression n'est pas vide**. Si la plus proche n'a pas de
   pression, il passe à la suivante.
3. Il garde les valeurs **telles quelles** (seulement converties : pascals en hPa, kelvins en °C).
   Une valeur vide reste vide : **rien n'est jamais inventé ni corrigé**. Une valeur absurde écarte la
   station (pression) ou la valeur (température, humidité).
4. Avec chaque valeur, le hub affiche **« Source : Météo-France, Licence Ouverte Etalab 2.0 »** et la
   **date de dernière mise à jour** de la donnée (obligations de la licence).

**Ce qui est envoyé à Météo-France :** une date et votre clé. **Aucune position, aucun nom de base.**
(Le choix de la station se fait chez nous, dans le fichier reçu.)

Qualité du choix, calculée pour chaque valeur : âge de la mesure (3 h au plus par défaut), distance
de la station, écart d'altitude entre la station et la base (si la hauteur de la base est connue, 200 m
au plus par défaut). Ces seuils sont des **valeurs de départ non mesurées** : à fixer par un protocole
(`AGENTS.md` § 4 ter) avant de s'y fier.

## 2. Licence et coût

- Les données sont **gratuites**, sous **Licence Ouverte Etalab 2.0** : réutilisation libre, y compris
  commerciale, à condition de **ne pas les altérer**, de citer **Météo-France** comme source et
  d'indiquer la **date de dernière mise à jour**.
- Précision du propriétaire : **nous n'avons aucun but commercial** avec ces données.
- Il faut un **compte nominatif** sur le portail de Météo-France, accepter ses conditions et
  **s'abonner** à l'API « paquet d'observations ». La **clé est strictement personnelle** : ne jamais la
  partager ni la publier ; en cas de fuite, la réinitialiser et prévenir Météo-France.
- Météo-France **ne garantit pas la disponibilité** du service et peut changer les données ou les
  limites sans préavis : le hub ne doit jamais dépendre de cette source pour fonctionner.

## 3. Mettre la clé en place (étape par l'administrateur)

1. Créer le compte, s'abonner, générer une **clé d'API** (pas un jeton).
2. Écrire la clé **seule sur une ligne** dans un fichier **hors du dépôt**, lisible par le seul compte
   du hub (par exemple `/etc/rtkc/secrets/meteofrance.cle`, droits 600). Le hub n'écrit jamais la
   clé ailleurs, ni dans le journal, ni dans la base : seul le **chemin** du fichier est gardé.
3. Dans les réglages des sources météo (par l'API du hub, comme dans
   [Installer Open-Meteo](installer-open-meteo.md) : Vigie n'a pas encore de carte pour ce réglage),
   module **Météo-France** : mode de clé **en-tête**,
   champ **`apikey`**, sans préfixe, et le chemin du fichier.
4. Adresse (non vérifiée à l'usage réel, à confirmer au premier appel) :
   `https://public-api.meteofrance.fr/public/DPPaquetObs/v2/paquet/stations/infrahoraire-6m?date={date6}&format=json`
   (`{date6}` : voir plus bas). La clé ne va **jamais** dans l'adresse (le hub refuse une adresse
   avec un paramètre de type clé).

**Jeton OAuth2 (étape ultérieure, non écrite).** Le portail propose aussi un jeton valable **1 heure**
à renouveler par un appel à part. C'est une dépendance en plus (un appel de jeton à planifier) : on
commence par la clé d'API. Si Météo-France retirait la clé, le jeton serait l'étape suivante.

## 4. Limites et arrêts

- Quota officiel : **100 requêtes par minute** ; une toutes les 6 minutes suffit largement. Les
  réglages du socle (débit par minute, quota du jour, alerte à 80 %) s'appliquent comme pour
  Open-Meteo, avec leurs valeurs les plus basses par défaut.
- **Premier refus 401 ou 403 : arrêt complet** jusqu'à une action de l'administrateur (clé périmée ou
  mauvais abonnement). **429 : le hub attend** le délai indiqué par Météo-France (Retry-After), sinon
  une attente croissante.
- Une réponse illisible, hors bornes ou sans station utilisable : **rien n'est gardé**.

## 5. Ce que le socle offre à ce module (branché le 16/12/2026)

Météo-France exige une **date** et rend **toutes les stations** d'un coup. Le socle (`meteo_sources.h`)
offre donc :

1. un champ facultatif **`analyser_cellule`** dans la description d'un module : quand il existe, le
   socle l'appelle **à la place** de `analyser` et lui donne la cellule demandée. Le module Météo-France
   l'utilise (`mh_meteo_france_analyser_cellule`) ;
2. une accolade **`{date6}`** dans l'adresse : « maintenant moins 720 s » (retard de publication
   **supposé, non vérifié**), arrondi vers le bas à un multiple de 6 minutes, au format
   `AAAA-MM-JJTHH:MM:00Z`. Un gabarit **sans `{lat}` ni `{lon}`** est permis quand `{date6}` est présent : rien
   de la position n'est alors envoyé. `{lat}` sans `{lon}` (ou l'inverse) reste refusé ;
3. une **réponse partagée** : une adresse qui ne dépend d'aucune cellule est téléchargée **une fois par
   cycle de 6 minutes** et sert toutes les cellules (aucune requête de plus, aucun appel de plus compté sur
   le quota). Changer un réglage jette la réponse gardée ;
4. la **qualité du choix** rangée avec la valeur (colonnes `choix_*` de `meteo_obs`, migration 0154) et
   rendue par la route d'une base (`series[].choice` : station, distance, âge, écart d'altitude, origine de
   l'altitude). La hauteur de la base n'est pas transmise au module : l'écart d'altitude station / base reste
   vide, et le contrôle d'altitude du module ne joue pas encore.

## 6. Ce qui est essayé, ce qui ne l'est pas

Essayé (sans aucun appel réel) : lecture de réponses **inventées d'après la documentation** (JSON et
CSV, valeurs vides, stations sans pression, pascals et kelvins), choix de la station et repli,
distance, âge, altitude ; **faux serveur** sur 127.0.0.1 : clé en en-tête `apikey`, date de 6 minutes,
aucune position envoyée, débit, quota, 429 avec Retry-After, 503, arrêt au premier 401 puis 403,
clé illisible ; fuzz ; ASan, UBSan, valgrind ; gcc-14 et clang-18.

**Pas essayé :** aucun appel au vrai service, aucun compte, aucune vraie clé ; le branchement dans les
routes du hub et la page d'administration (voir 5) ; l'affichage de la mention dans l'interface.

### À vérifier au premier appel réel (avec l'accord du propriétaire)

1. Adresse de base exacte (`public-api.meteofrance.fr/public/DPPaquetObs/v2`) et chemin du paquet de
   toutes les stations ; la clé en en-tête `apikey` (connue par des projets tiers, pas par la doc).
2. Forme exacte de la réponse : tableau JSON ou autre enveloppe ; noms des champs (`lat`, `lon`,
   `validity_time`, `pres`, `t`, `u`, `geo_id_insee`), unités (Pa, K, %), valeurs vides ; présence
   d'un champ d'altitude de la station (sinon il faut la liste des stations, `liste-stations`).
3. Combien de stations ont une `pres` non vide près de chaque base (au sol, par pas de 6 minutes).
4. Délai entre l'heure de la mesure et sa mise à disposition (le retard de 12 minutes est supposé) ;
   que répond le service si la date demandée n'est pas encore publiée (404 ?).
5. Taille réelle de la réponse (la limite du module est de 24 Mio) et temps de téléchargement.
6. Corps des erreurs 401, 403, 429 et présence d'un en-tête Retry-After.
7. Durée de vie maximale d'une clé et ce qui l'invalide (changement d'abonnement).
8. Le texte exact de mention exigé par Météo-France (nom, lien, date).
9. Chemin de jeton (`/token` ou `/oauth2/token`) si le jeton est un jour utilisé.

Sources : rapport de recherche du 16/12/2026 (catalogue public du portail Météo-France, licence des
API d'observation et AROME), `docs/conception/meteo-france.md`, `AGENTS.md` § 4 bis, § 5.
