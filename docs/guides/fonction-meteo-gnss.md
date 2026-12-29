# Fonction : météo GNSS

Les signaux des satellites sont ralentis par l'atmosphère. Le hub peut mesurer ce retard à chaque
base et le rendre utile :

1. **export SINEX-TRO** : le retard dû à l'air (la troposphère), base par base, dans un fichier au
   format standard des météorologues ;
2. **contrôle EPN** : comparaison de ce retard avec une station de référence du réseau européen
   EPN ;
3. **ionosphère** : l'agitation de la haute atmosphère (indice **ROTI**), et l'indice d'orage
   magnétique **Kp** publié par la NOAA ;
4. **sources météo** : la pression, la température et l'humidité de l'air, données par le serveur
   Open-Meteo **inclus dans le hub**, ou par un service extérieur au choix de l'administrateur, pour estimer
   la part « sèche » du retard de la troposphère.

**Les quatre sont éteints par défaut.**

**Où les trouver à l'écran.** Dans Vigie, rubrique **Réseau › Météo et ionosphère**. La rubrique est
toujours visible, même quand tout est éteint : son bandeau dit alors « Météo et ionosphère : éteint »,
ce qui peut être allumé aujourd'hui et ce qui viendra plus tard (les avis pour les antennes).

**Un geste pour tout allumer ou tout éteindre.** L'interrupteur du bandeau est l'**interrupteur
d'ensemble**. Un clic ouvre une fenêtre qui dit quels services seront contactés, ce qui sera réglé et
ce qui reste éteint ; rien n'est envoyé avant le clic « Allumer ». La page allume alors, l'une après
l'autre, chaque partie **prête**. Une partie sans adresse (le Kp et l'EPN sur un hub neuf) reste éteinte
et dit pourquoi : la page ne pose aucune adresse. Pour Open-Meteo, le hub a déjà celle de son serveur
inclus ; une adresse réglée à la main est gardée telle quelle.
Exception : une adresse gardée qui appelle le service en ligne sans « models= », ou qui nomme un modèle
écarté de ce hub, n'est pas allumée ; la page le dit et mène au champ à corriger.
Un champ tapé mais pas enregistré doit d'abord être enregistré ou annulé : la page le demande.
Au clic de la fenêtre, la page relit d'abord les réglages du hub : si quelqu'un les a changés
entre-temps, rien n'est envoyé et la fenêtre est montrée de nouveau, à jour.
Si le hub refuse une étape, la page s'arrête, montre l'état vrai et propose « Réessayer ce qui reste ».
L'interrupteur d'ensemble **ne donne jamais l'accord d'une base** : une base dont le propriétaire n'a
pas donné son accord n'est jamais interrogée. Il est montré allumé dès qu'une partie l'est.

Dessous, chaque partie a **son interrupteur**, qui passe au vert une fois
allumé : Open-Meteo, l'agitation de l'ionosphère (ROTI), l'indice Kp, l'export SINEX-TRO et la
comparaison avec l'EPN. Le bandeau compte les parties allumées (« 2 parties sur 4 » ; le Kp compte
avec l'ionosphère). Seul un **administrateur** peut changer ces réglages ; un opérateur ou un
lecteur voit l'état. Une partie qui a besoin d'une adresse (Kp, EPN) dit « pas prêt »
tant qu'elle n'en a pas, et mène au champ à remplir, sous « Avancé ». C'est le **seul endroit** où ces
réglages se changent : **Système › Données** n'a plus de groupe « Météo GNSS », seulement une ligne
qui mène ici.

## 1. Avant de commencer : quel hub ?

Ces quatre fonctions sont propres au **hub en C**. C'est lui que construit et installe
`deploy/install.sh` : l'image du hub ne contient plus que le hub C. L'ancien hub en Rust, qui ne
les a pas, n'est plus installé.

Source : `README.md` (« Ce que fait le hub »), `deploy/docker/hub.Dockerfile`.

## 2. Export SINEX-TRO

**Ce que c'est.** Un fichier par base et par jour, qui donne le retard total dû à la troposphère
(une part calculée par une formule standard, plus la part humide estimée par le calcul PPP de la
base) et le nombre de satellites. Pas de gradient : le calcul PPP n'en estime pas.

**L'allumer :**

1. Vigie : **Réseau › Météo et ionosphère**, panneau « Troposphère », interrupteur « Export
   SINEX-TRO ». Le changement est inscrit au journal.
2. Le retard humide vient du **calcul PPP de la base** : ce calcul s'active base par base, dans
   la fiche de la base.
3. Le fichier se télécharge dans la **fiche de la base**, onglet **Réglages et accès**, carte
   « Autres données ».

Source : `CHANGELOG.md` (météo GNSS 1/3), `docs/manuel/fr/guide-proprietaire.md` (PPP et SSR).

## 3. Contrôle EPN

**Ce que c'est.** À la demande d'un administrateur, le hub télécharge le fichier SINEX-TRO public
d'une station de référence choisie, et le compare, à chaque instant donné par ce fichier, au retard mesuré à la base :
écart brut, et écart corrigé de la différence de hauteur, avec leurs statistiques. Le résultat
s'affiche dans la **fiche de la base**, onglet **Réglages et accès**, carte « Autres données », bloc
« Comparaison avec une station EPN ». Un seul contrôle à la fois par base. Si la station est changée
ou la comparaison éteinte pendant le téléchargement, le résultat n'est pas gardé.

**Il ne donne aucun verdict** (« bon » ou « mauvais ») : les seuils restent à fixer par un
protocole de mesure.

**L'allumer :**

1. **Réseau › Météo et ionosphère**, panneau « Troposphère », sous « Avancé » : donnez
   l'**adresse** du fichier public de la station de référence. Le hub n'en a **aucune par défaut**.
2. Même panneau, interrupteur « Comparaison avec l'EPN ». Inscrit au journal.
3. Dans la fiche de la base, bloc « Comparaison avec une station EPN », un administrateur choisit la
   station de référence, puis clique « Contrôler » pour un jour.

**L'éteindre efface les comparaisons.**

Source : `CHANGELOG.md` (météo GNSS 2/3), `AGENTS.md` § 4 ter.

## 4. Ionosphère : ROTI et Kp

**ROTI.** Pour chaque base, le hub calcule toutes les 5 minutes un indice de l'agitation de
l'ionosphère, à partir des mesures sur deux fréquences du flux de la base. Il garde **24 heures**
de valeurs par base. L'équipe du hub les voit à deux endroits :

- **Réseau › Météo et ionosphère**, panneau « Ionosphère » : la médiane du réseau et la base la plus
  agitée (celle dont la médiane est la plus haute), avec un lien vers sa fiche. Seules comptent les
  bases mesurées depuis moins d'une heure, ni archivées ni en quarantaine. Si les mesures se sont
  arrêtées, la page le dit, avec l'heure de la dernière. Par l'API : `GET /api/v1/meteo/iono/bases` ;
- la **fiche d'une base**, onglet « Qualité » : la courbe des 24 dernières heures. Par l'API :
  `GET /api/v1/bases/{mp}/iono` (`detail=false` : sans le détail par satellite).

Ce sont des valeurs brutes : le hub ne dit pas à partir de quand l'agitation gêne la mesure.

**Kp.** L'indice public de la NOAA (agence américaine) peut s'y ajouter. Le hub n'a **aucune
adresse par défaut** : l'administrateur la donne. Le hub le relit au plus tous les quarts d'heure
et ne montre que l'échelle « G » publiée par la NOAA. Le même panneau affiche la valeur, le niveau G
s'il y a un orage magnétique, et la courbe de 72 heures. Si rien n'a été reçu, il le dit, avec l'âge de
la dernière tentative. Une valeur de plus de 9 heures est dite ancienne : la page ne conclut plus, ni au
calme ni à l'orage. Cette limite est provisoire.

**L'allumer :** **Réseau › Météo et ionosphère**, panneau « Ionosphère » (inscrit au journal). L'indice Kp suit la mesure de l'ionosphère : il ne marche que si
elle est allumée, et la page le dit. Éteindre la mesure garde le réglage du Kp. Quand on la rallume
alors qu'un indice Kp est resté réglé, la page demande : « Avec l'indice Kp » (le hub téléchargera
de nouveau son fichier) ou « Sans l'indice Kp » (rien ne sort du hub). Rien n'est envoyé avant ce
choix.

**L'éteindre efface tout.** Aucun seuil n'est inventé, et rien de personnel n'est gardé.

Source : `CHANGELOG.md` (météo GNSS 3/3).

## 5. Sources météo (Open-Meteo, puis Météo-France et IGN)

**Ce que c'est.** Une base commune (« le socle ») et des **modules**, un par service météo. Le
premier module est **Open-Meteo**. Les modules Météo-France et IGN viendront s'y brancher plus tard,
sans toucher au reste : chacun est un fichier de plus dans le hub, avec ses propres réglages.

**Avec le serveur inclus dans le hub.** Éteint d'origine, il s'allume d'un clic, puis « Allumer » dans la fenêtre. Le serveur Open-Meteo tourne à côté du hub et
calcule les valeurs sur place : **aucune position n'est envoyée**, donc aucun accord n'est demandé et il n'y a ni clé, ni budget à surveiller.
L'hébergeur des données du modèle (Amazon, États-Unis) voit l'adresse IP du hub et peut en déduire une bande de latitude d'environ
90 km ou plus. Détail :
[le serveur météo du hub](../exploitation/meteo-serveur-local.md). **Tout ce qui suit sur l'accord, la clé, le débit et le
quota concerne un service extérieur**, que l'administrateur peut choisir à la place.

**Ce qu'il fait.** Pour chaque base qui a une position (et, avec un service extérieur, l'accord de son propriétaire), le hub
demande au serveur la pression de surface, la température et l'humidité de la **case de la grille** où se
trouve la base, et range la réponse avec sa source et son heure. La pression vient en premier :
c'est elle qui compte pour la part sèche du retard. Cette pression est la sortie d'un **modèle**
de prévision, pas une mesure ; elle est rangée comme « analyse », jamais comme « observation ».

**Le choix de l'administrateur.** Open-Meteo se règle à l'écran, dans **Réseau › Météo et ionosphère**, panneau
« Open-Meteo » : interrupteur, état du service en une phrase et, sous « Avancé », le choix entre le serveur du hub et une
autre adresse (avec son budget d'appels). Le guide est [Open-Meteo, la météo du hub](installer-open-meteo.md). La page ne montre que le module Open-Meteo, quels
que soient les modules présents dans le hub ; les autres réglages décrits ci-dessous (autre module,
clé, délai, seuil d'alerte) se font par l'API du hub. Le réglage complet comprend :

1. l'interrupteur (éteint) ;
2. la **liste des modules** présents dans le hub : l'administrateur en choisit **un seul**. Un
   module absent du programme n'apparaît pas. Par défaut, aucun n'est choisi et **rien n'est envoyé** ;
   l'interrupteur de la page choisit Open-Meteo, avec le serveur du hub ;
3. les réglages **du module choisi seulement** : adresse du service, fichier de secrets de la clé
   (facultatif), manière d'envoyer la clé, débit par minute, quota par jour ;
4. les réglages communs : grille de position, relecture, âge maximal, conservation, délai, seuil
   d'alerte du quota ;
5. l'accord d'une base ;
6. l'état : appels du jour sur le quota, âge de la dernière valeur, source et mention d'attribution.

**Un seul module à la fois, et pourquoi.** Mélanger deux sources sans le dire donnerait des
valeurs de provenances différentes sous une même étiquette. Le hub garde donc un module actif, et
chaque valeur porte sa source. Le réglage `active_modules` est déjà une liste ordonnée : un ordre de
priorité pourra être ajouté plus tard sans changer les routes. **Changer de module est inscrit au
journal et efface les valeurs de l'ancien.** Son compteur du jour, une pause demandée par son
service et une suspension restent gardés sous son nom (voir « Limites et protections »).

**Ce qui est envoyé à un service extérieur.** Seulement le centre d'une case de la grille : **0,1° par défaut,
jamais plus fin que 0,01°**. La **hauteur n'est jamais envoyée**. **Une requête par case**, même si
plusieurs bases s'y trouvent. Rien d'identifiant : ni nom de base, ni numéro de compte, ni adresse
du hub (seule l'identité du programme, « RTK Community-hub »).

**Accord par base (service extérieur).** Éteint par défaut : tant que le propriétaire de la base ne l'a pas donné, la
base n'est pas interrogée. Seul le propriétaire peut le **donner** ; lui ou un administrateur peut le
**retirer** : les valeurs gardées pour la case sont alors effacées, sauf si une autre base avec accord
est dans la même case. **Quand une base change de propriétaire** (ou n'en a plus, par exemple parce que
son compte est supprimé), l'accord de l'ancien est effacé de la même façon ; le nouveau propriétaire
décide à son tour. Si le hub était justement en train d'interroger le service, la réponse n'est ni gardée
ni montrée. À l'écran : page **Bases**, bandeau « Voir et décider », ou fiche d'une base, onglet
« Réglages et accès », rangée « Météo de cette base ». Le point qui serait envoyé est montré avant l'accord.

**Lire les valeurs d'une base.** Fiche de la base, onglet **Qualité**, carte « Météo de cette base » :
la dernière analyse et son âge, la pression, la température et l'humidité du modèle, puis les courbes
de pression et de température sur sept jours. La carte n'apparaît que si Open-Meteo est allumé.

- Elle est réservée à **l'équipe du hub** (administrateur, opérateur). Le propriétaire voit son
  accord, pas les valeurs.
- **Ouvrir la fiche peut faire partir un appel** vers Open-Meteo, si la valeur gardée a dépassé le
  délai de relecture. Une fiche laissée ouverte n'en demande une autre que lorsque la dernière
  analyse dépasse l'âge maximal, et une fois par heure au plus. Si le hub n'a pas pu répondre, la
  carte le dit et la fiche réessaie au bout de 5 minutes.
- Une valeur trop ancienne est dite « trop ancienne » et n'est plus montrée comme valeur courante,
  même si la fiche reste ouverte. L'heure de l'analyse est en UTC.
- Sans aucune valeur, la carte dit si la source est en panne, en pause ou arrêtée.
- La pression est **ramenée à l'altitude de l'antenne** si la correction d'altitude est réglée ; la
  carte montre alors les deux pressions et dit que le hub a modifié la valeur. Sinon elle dit
  pourquoi. Les courbes restent à l'altitude du modèle. Voir
  [Correction d'altitude](meteo-altitude-ign.md).
- Avec un service extérieur, sans accord, aucun chiffre n'est montré, même si une base voisine de la même case a donné le sien.

**Voir quelles bases sont couvertes.** Réseau › Météo et ionosphère, panneau **Bases couvertes** : « 12 bases
couvertes sur 40 », la liste des bases avec leur dernière valeur gardée, et ce qui manque aux autres. Le
panneau n'apparaît que si Open-Meteo est allumé.

- L'ouvrir ou le relire **ne fait partir aucun appel** : il montre seulement ce que le hub a déjà reçu.
- Une base couverte a une position et, avec un service extérieur, un accord. Avec le serveur du hub, la liste n'a ni
  colonne « Accord », ni rappel, ni budget. Les bases distantes ne sont pas concernées.
- « Voir les bases sans accord » filtre la liste. « Prévenir les propriétaires sans accord »
  (administrateur) envoie **un courriel par propriétaire**, quel que soit le nombre de ses bases, et au plus
  un tous les 7 jours. **Ce n'est pas un accord** : le courriel mène à la page Bases, où le propriétaire
  choisit. Un propriétaire sans adresse de courriel, ou dont le compte est fermé, n'est pas prévenu.
- Ce rappel suit le réglage « Prévenir le propriétaire » (Système › Données), **éteint d'origine**, et
  demande un courriel du hub réglé (`SMTP_URL`, `SMTP_FROM`) et un journal des actions gardé au moins 7 jours.
- Si trois courriels de suite ne partent pas, l'envoi s'arrête. Si le hub s'arrête pendant un envoi, le
  courriel en cours se termine et aucun autre ne part. Dans les deux cas, les propriétaires qui n'ont rien reçu
  restent à prévenir : relancez le rappel.
- Une base sans valeur dit pourquoi : si Open-Meteo est en panne, en pause, arrêté ou à bout de quota, la liste
  l'écrit au lieu de promettre une valeur.
- Le budget affiché (8 relevés par case et par jour) est celui d'un relevé régulier **qui n'existe pas
  encore** : aujourd'hui, un appel ne part que lorsque l'équipe ouvre la fiche d'une base couverte. S'il y a plus
  de cases que le quota n'en porte, la page le dit ; avec l'offre gratuite et un quota de 8 000 ou plus, elle dit
  qu'un serveur local est nécessaire pour les autres cases.

Par l'API : `GET /api/v1/meteo/bases` (équipe) et `POST /api/v1/meteo/accord/rappel` (administrateur).

**L'appel d'essai de l'administrateur respecte aussi l'accord** : il est refusé (code 409, rien n'est
envoyé) sur une case où se trouve une base du hub alors qu'aucune base de cette case n'a donné son
accord. Une case sans base, ou avec au moins une base d'accord, passe.

**La clé d'API est facultative.** Sans clé : l'offre gratuite. Avec une clé : l'offre payante, **au
choix de chaque installation** ; la clé se lit dans un **fichier de secrets hors du dépôt** (lignes
`NOM=VALEUR`), son chemin est un réglage. Le nom de l'en-tête ou du paramètre et le préfixe
éventuel sont aussi des réglages. **La clé n'est jamais renvoyée par l'API, jamais journalisée,
jamais rangée en base** : l'administration dit seulement « clé lisible » ou non.

**Limites et protections.**

- **Débit** réglable, le plus bas par défaut (1 appel par minute) ; **quota par jour** réglable (24
  par défaut) avec **alerte à 80 %** et arrêt quand il est atteint. Le compteur est noté **avant**
  l'appel.
- **Premier refus (401 ou 403)** : le module se **suspend** jusqu'à une action de l'administrateur
  (changer ses réglages, ou « Reprendre »). **429** : le hub attend le temps demandé par le service
  (en-tête `Retry-After`, ou à défaut l'heure de remise à zéro annoncée), **24 heures au plus** : une
  demande plus longue compte pour 24 heures. Sans indication, l'attente double de 60 s à 1 heure.
  Panne, délai dépassé, réponse illisible ou sans donnée : même attente qui double. Une
  **erreur 400** (modèle, variable ou position refusés par le service) n'ajoute aucune attente :
  nouvel essai au rythme normal.
- **Ce qui n'est jamais oublié.** Éteindre puis rallumer, changer de module, de grille ou d'un
  réglage, ou lancer « Reprendre », ne remet à zéro **ni le compteur d'appels du jour, ni le nombre
  de refus du jour, ni la pause demandée par une réponse 429**. L'état affiché est alors `limite`,
  et `limit_until` donne la fin de la pause. « Reprendre » lève une suspension (401, 403), jamais
  une pause 429. La pause appartient au serveur qui l'a demandée (nom et port de l'adresse) : si
  l'adresse passe à un autre serveur, par exemple un serveur local, elle ne le retient pas ; si
  l'adresse revient au premier, la pause est retrouvée. Le même serveur écrit autrement est
  reconnu : majuscules, port d'origine écrit ou non (`:443` en https, `:80` en http), point final
  du nom. **Limite** : deux noms différents d'une même machine (son nom et son adresse IP, un
  alias) sont pris pour deux serveurs. Si un second serveur demande lui aussi une pause pendant
  la première, le hub garde la plus longue des deux, pour toute adresse.
- **Une pause finit toujours d'elle-même, en 24 heures au plus.** Si son échéance est fausse (heure
  de la machine en avance au moment du 429, état abîmé), le hub la ramène à 24 heures à partir de
  l'heure courante. L'attente après une panne est bornée de la même façon.
- **État `illisible`.** Si l'état gardé d'un module ne se relit pas (abîmé, ou écrit par une autre
  version du hub), le hub n'appelle plus : il n'a plus de compteur fiable. Éteindre puis rallumer
  ne le répare pas. Cliquez sur « Reprendre » (page **Météo et ionosphère**, en administrateur ; par
  l'API : champ `resume_module` du réglage), ou changez un réglage du module : il est remis en
  service. Le compteur du jour et la pause sont gardés quand ils sont encore lisibles, sinon le
  compteur repart de zéro.
- **Aucune valeur inventée** : réponse absente, illisible ou hors bornes (pression de 300 à 1100
  hPa, température de −90 à 60 °C, humidité de 0 à 100 %) = rejetée en entier, et la page montre « — ».
  Une valeur plus vieille que l'**âge maximal** (3 h par défaut) n'est jamais montrée. Un saut de
  pression de plus de 15 hPa en une heure est marqué « qualité 1 » au lieu d'être corrigé.
- **Conservation 31 jours**, avec purge. **Éteindre efface toutes les valeurs**, pas le compteur
  du jour ni une pause en cours.

**Les faits sur Open-Meteo** (pages officielles lues le 16/12/2026, sans aucun appel aux points
d'accès de données) :

- offre **gratuite sans clé**, réservée à l'**usage non commercial** ; offres payantes avec clé
  (paramètre `apikey`), sur un autre hôte (`customer-api.open-meteo.com` ; le gratuit est
  `api.open-meteo.com`). Cette offre en ligne n'est jamais employée
  d'origine : l'administrateur la choisit. Le
  projet n'a **aucun but commercial** ; si une installation en a un, c'est à elle de choisir son offre
  payante et de mettre sa clé ;
- limites gratuites annoncées : 600 par minute, 5 000 par heure, 10 000 par jour. Un appel qui demande
  **plus de 10 variables** ou **plus de 2 semaines** compte pour **plusieurs** appels ;
- variables utiles : `surface_pressure`, `pressure_msl`, `temperature_2m`, `relative_humidity_2m`,
  `dew_point_2m` ; la vapeur d'eau intégrée (`total_column_integrated_water_vapour`) n'existe que
  pour certains modèles (ECMWF, GFS 0,11°) ; pour ECMWF et Météo-France la pression de surface est
  **calculée** (confirmé le 16/12/2026 par appel réel) depuis la pression ramenée au niveau de la mer, la température et l'altitude du terrain ;
- les heures sont en ISO 8601 **sans « Z »** (heure du fuseau demandé, GMT par défaut) ; une erreur est
  un HTTP 400 avec `{"error":true,"reason":"..."}` : le hub la rejette et **ne reprend pas** le texte
  de la raison (il peut citer l'adresse demandée, donc la clé) ;
- les données sont sous licence **CC BY 4.0** : la mention « Weather data by Open-Meteo.com » avec son
  lien est **affichée à côté de chaque valeur** dans l'administration.

**Vérifié le 16/12/2026 par 3 appels réels** (accord du propriétaire ; offre gratuite, sans clé,
point générique 48,9 N / 2,3 E, User-Agent « RTK Community-hub », aucune donnée du propriétaire) :

- **forme « hourly »** : heures ISO 8601 **sans « Z »** (`2026-12-16T13:00`), un tableau par variable,
  `hourly_units`, `utc_offset_seconds`, une journée entière de 24 heures par défaut. Aucun bloc
  `current` n'a été demandé : cette forme-là reste lue mais jamais vue ;
- **erreur 400** : HTTP 400 avec `{"error":true,"reason":"..."}` ; la raison **cite le nom de la variable
  fautive** (ce qui confirme qu'il ne faut jamais la recopier) ;
- **en-têtes de quota** présents sur une réponse 200 : `X-RateLimit-Cost` (1.0), `-Limit` (600.0),
  `-Remaining` (598.0), `-Reset` (instant Unix en secondes) et `-Window` (60). Le hub les lit (coût,
  limite, reste, remise à zéro) pour son compteur et les affiche ; **sans eux, rien ne change** ;
- **altitude** : `elevation` rendue (36,0 m) est celle du **modèle de terrain**. Avec le paramètre
  `elevation=136`, l'altitude rendue est 136,0 et la pression de surface baisse de **12,3 hPa**,
  la pression ramenée au niveau de la mer ne change pas, la température baisse de 0,6 °C. Donc la
  **pression de surface est DÉRIVÉE** par la source (pression au niveau de la mer, température et
  altitude), pas mesurée : chaque valeur d'Open-Meteo porte `pressure_derived: true` (colonne
  `p_derivee`, migration 0155), affichée à côté de la valeur ;
- **aucune valeur `null`** sur cet échantillon (une seule journée : cela ne prouve rien pour les autres
  cas).

Ces réponses réelles sont gardées **telles quelles** dans `c/rtkc-hub/tests/donnees/` (source :
Open-Meteo.com, CC BY 4.0, point générique, 16/12/2026) et servent d'essai à l'analyseur. Elles ont
révélé **un défaut corrigé** : à 13 h 57 la réponse portait déjà l'heure 14:00 (une prévision), que le
hub acceptait à cause de sa tolérance de 10 minutes ; en forme « hourly », une heure à venir est
maintenant toujours écartée (valeur retenue : 13:00).

**Toujours non vérifié** : les réponses **429** et leur corps ; une série `hourly` **interrompue** ;
la **vapeur d'eau intégrée** ; le modèle **best_match** (modèle réellement choisi pour un point) ; les
**prix** ; le comportement **près de la limite** (avec les en-têtes, le hub s'arrête quand le reste
tombe à zéro ou attend la remise à zéro annoncée sur un 429, mais cela n'a jamais été vu en vrai) ;
le poids d'un lot de points. Les essais d'ensemble tournent contre un **faux serveur sur la machine
elle-même**.

**Limites publiées et valeurs prudentes.** La limite publiée de l'offre gratuite est de **600 appels
par minute** (5 000 par heure, 10 000 par jour) et les en-têtes le confirment. Le hub **garde ses valeurs
prudentes par défaut** (1 appel par minute, 24 par jour : ce sont des plafonds de politesse, pas la
limite du service), et l'administration affiche, dans les réglages du module, les **limites publiées**
et ce qui est vérifié ou non, avec le reste annoncé par la source quand elle l'a dit.

**Appels réels suivants.** Tout nouvel appel réel (une clé, un autre point, une erreur 429) reste soumis à
l'accord du propriétaire, un appel à la fois, déclenché à la main (route d'essai), jamais en boucle.
Restent à regarder, dans cet ordre : une réponse `current`, la présence éventuelle de `null`, le
contenu d'une 429 (seulement si la source la renvoie sans qu'on la provoque), la vapeur d'eau, le
modèle `best_match`.

**Ajouter un module à réponse multi-points (Météo-France).** Le socle sait aussi : donner la cellule à
l'analyseur du module (`analyser_cellule`), mettre la date dans l'adresse (`{date6}`, maintenant moins 12
minutes arrondi à 6 minutes, retard supposé non vérifié), télécharger **une seule fois par cycle** une
réponse qui ne dépend d'aucune cellule, et ranger la **qualité du choix** (station, distance, âge, écart
d'altitude, origine). Voir `docs/guides/meteo-france.md`.

**Ramener la valeur à l'altitude de l'antenne.** Une pression se rapporte à l'altitude de la station ou du
modèle de la source, pas à celle de l'antenne : environ 1 hPa tous les 8 m, soit 2,3 mm de retard sec par
hPa. Le réglage **Plafond d'écart d'altitude** (0 par défaut : aucune correction d'un écart non nul) et la
**méthode** (automatique, standard, température réelle) sont dans la carte « Sources météo ». À la lecture
d'une base, si sa hauteur est connue et si le géoïde est réglé (Système › Altimétrie), le hub ajoute à la
valeur de la source une section `altitude` : valeur corrigée, méthode, écart, incertitude, altitude de la
source (donnée par la source, sinon le relief IGN installé), géoïde employé ; sinon la **raison du refus**
(hauteur de la base inconnue, géoïde absent, relief non installé, écart au-dessus du plafond). **La valeur de
la source n'est jamais modifiée**, l'humidité n'est pas corrigée. Détail : `docs/guides/meteo-altitude-ign.md`.
Essayé : réglage, refus avec sa raison (hauteur inconnue, géoïde éteint), valeur de la source intacte, formules
(`test_meteo_alt`) ; **non essayé** : une correction réussie de bout en bout avec de vraies grilles de géoïde
et de relief.

**Ajouter un autre module.** Météo-France est branché (`src/meteo_france.c`) ; l'IGN apporte la correction d'altitude (relief et géoïde), pas une source de valeurs. Pour un nouveau module : un fichier `src/meteo_<nom>.c` qui décrit le module (identifiant,
nom, mention de licence, type de valeur, aide d'adresse, analyse de la réponse) ; une ligne dans la
liste `MH_METEO_MODULES` de `src/meteo_sources.c` ; le fichier dans `mk/meteo_sources.mk`. La liste
de l'administration, la table, le cache, le débit, le quota, le journal, l'accord par base et les
routes ne changent pas.

Source : `c/rtkc-hub/src/meteo_sources.h`, `CHANGELOG.md`
(« Hub C, sources météo »), pages officielles d'Open-Meteo (lues le 16/12/2026).

## 6. Ce qui est gardé

| Fonction | Ce qui est gardé | À l'extinction |
| --- | --- | --- |
| Export SINEX-TRO | les fichiers par base et par jour | non précisé dans le dépôt |
| Contrôle EPN | les comparaisons par base | effacées |
| ROTI et Kp | 24 heures de valeurs par base | tout est effacé |
| Sources météo | pression, température, humidité par case de la grille, **31 jours** par défaut (réglable de 1 à 365), et le compteur d'appels du jour | les valeurs sont effacées ; le compteur du jour, une pause demandée par le service (429) et une suspension sont gardés |
| Rappel d'accord aux propriétaires | au journal des actions : numéro du compte prévenu, date, nombre de bases ; **ni nom ni adresse** | gardé la durée du journal (182 jours au plus) |

Aucune de ces fonctions ne concerne les rovers. Seule donnée personnelle : les numéros de compte du rappel d'accord.

Source : `CHANGELOG.md` (météo GNSS 1/3 à 3/3).

## 7. Ce qui est éteint par défaut

- **Météo GNSS** (export SINEX-TRO) : éteint.
- **Contrôle EPN** : éteint, et sans adresse de station de référence.
- **Ionosphère** (ROTI, Kp) : éteint, et sans adresse pour le Kp.
- **Sources météo** : éteintes, **aucun module choisi**, aucune clé, et aucune base n'a donné son accord. Seule
  l'adresse du serveur inclus est déjà remplie.
- Le **calcul PPP** des bases, dont dépend l'export : à activer base par base.

Source : `CHANGELOG.md`, `docs/manuel/fr/guide-proprietaire.md` (PPP et SSR).

## 8. Ce que le dépôt ne précise pas

- Ce que devient l'export SINEX-TRO déjà produit quand on l'éteint.
- Les seuils d'un « bon » accord avec la station EPN : à fixer par un protocole de mesure (pas encore écrit dans ce dépôt).
- Le format réel d'Open-Meteo, les prix de ses offres payantes et ses réponses de limite (voir la
  section 5).
- Le serveur météo inclus a été essayé avec ses vraies données, hors Docker. L'indice Kp, l'EPN et l'offre en ligne
  d'Open-Meteo ne l'ont pas été : essais sur de faux serveurs, sur la machine elle-même.

Source : `CHANGELOG.md`.
