# NEAR, base par base

Propre au hub C. `NEAR` donne au rover la base la plus proche. Toutes les bases locales y sont
d'origine. Ce document dit lesquelles en sortent, et comment.

Une base écartée de NEAR **reste ouverte à qui la demande par son nom** : le hub écrit seulement la
marque `no-near` sur sa ligne de la table des sources, que le caster connaît déjà.

## 1. Ce qui écarte une base

| Cause | Qui | Retour |
| --- | --- | --- |
| retirée | un opérateur, avec un motif facultatif (80 caractères) | un opérateur |
| antenne déplacée | la surveillance | d'office, après une heure de verdict « ok » appuyé par trois positions au moins ; ou un opérateur |
| réservée à des comptes | l'administrateur (Comptes NTRIP) | l'administrateur |
| mise en service automatique, position à contrôler | le hub | d'office, après une heure de contrôle « ok » ; ou un opérateur |
| position du propriétaire à confirmer | le hub | d'office, dès qu'une 1005 ou 1006 est à 500 m au plus ; ou un opérateur |

- **Antenne déplacée** : la même condition que les autres actions de la surveillance (verdict
  « déplacée », confiance de 0,8 au moins, trois positions au moins, aucun mouvement attendu ni commun
  au réseau). L'état « dégradée » n'entre pas en compte : il sert aussi aux bases muettes. L'heure du retour
  compte à partir des premières positions : un flux régulier a aussi le verdict « ok » quand rien ne calcule
  sa position. Elle repart de zéro si les positions viennent à manquer, ou si la surveillance s'arrête plus de
  dix minutes.
- **Garde-fous** : dans deux cas, rien n'est retiré d'office et l'alerte `near:antennes` s'ouvre, avec
  le nom des bases. À l'équipe de vérifier, puis de retirer la base à la main.
  - **À la fois** : deux bases au moins, et plus d'un quart de celles dont la position est contrôlée. Le
    calcul est alors plus suspect que les antennes. Sont comptées les bases qui viennent d'être jugées
    déplacées, celles retirées d'office depuis moins de dix minutes, et celles déjà revenues à « ok »
    qui attendent leur heure. Un déplacement plus ancien et toujours confirmé n'est pas compté : il
    n'empêche pas de retirer la base suivante.
  - **Au total** : les retraits d'office laissent toujours à NEAR la moitié au moins des bases
    connectées qu'il pourrait donner. La seule base d'un réseau n'est donc jamais retirée d'office.
- Dans un petit réseau, la surveillance s'arrête avant : si deux bases au moins, et 30 % des bases
  suivies, sont jugées déplacées en même temps, elle y voit une anomalie commune, et ne tient plus aucune
  antenne pour sûrement déplacée. Jusqu'à six bases suivies, une deuxième base déplacée reste donc dans
  NEAR tant que la première n'est pas réparée ou mise de côté ; l'alerte de la surveillance le signale.
- Une base **sans contrôle de position** n'est jamais retirée d'office : le hub ne peut pas savoir si
  elle a bougé. C'est le cas quand `ppp_enabled` et `rtk_enabled` sont éteints, et de **toute base « à
  valider »** : la surveillance ne la suit pas, même avec le suivi PPP allumé.
- **Rendre une base déplacée** se fait depuis sa fiche (`PATCH`), pas en lot. Si elle est encore jugée
  déplacée, elle ressort au passage suivant. Si un opérateur l'avait aussi retirée, seul son retrait
  est levé : celui du hub reste.
- **Tout le réseau réservé** : la marque des bases retirées reste posée, et NEAR suit la liste de chaque
  compte (§ 4).
- **Base mise en service automatiquement** (accord donné à l'appairage, puis première 1005 reçue ;
  `docs/contrat-api/20-appairage.md`) : personne n'a encore regardé sa position. On peut la demander par
  son nom, mais elle reste hors de NEAR jusqu'au contrôle de cette position :
  - par le hub : verdict « ok » de la surveillance, appuyé par au moins 3 solutions PPP ou RTK et tenu
    **une heure**, et position publiée à 500 m au plus de la position de référence. Il faut donc que le
    suivi PPP ou le contrôle RTK de la base soit allumé. L'heure compte comme pour une antenne déplacée : à
    partir des premières positions, pas de la mise en service ;
  - ou par un opérateur, d'un clic : « Position contrôlée : faire entrer dans NEAR » sur la fiche. Le bouton
    manque si l'antenne est aussi jugée déplacée : l'interrupteur lève alors l'attente, puis l'autre retrait ;
  - ou parce qu'un opérateur lui donne sa position (`lat`, `lon`), ou la remet lui-même en service après un
    retour « à valider ». La suspendre puis la rétablir ne change rien à l'attente.

  Dès cette mise en service, la table des sources publie la position reçue (1005 ou 1006), à la place de celle
  donnée avant, même par un opérateur : la demande d'appairage n'en porte qu'une approchée, au centième de
  degré, jusqu'à près de 800 m plus loin. Un opérateur peut ensuite en enregistrer une autre.

  Une base qu'un opérateur met lui-même en service (« Mettre en service ») entre dans NEAR comme avant, avec
  la position déclarée, et les bases déjà en service ne changent pas.
- **Position donnée par le propriétaire** (`lat` et `lon` de `PATCH /bases/{mp}`). NEAR choisit d'après la
  position de la table des sources : celle du propriétaire est comparée à celle que la base envoie.
  - Elle doit être à **500 m au plus de la dernière 1005 ou 1006 reçue** de la base, sinon le hub la
    refuse (409 `position_far`). L'âge de ce message ne compte pas. Une 1005 qui n'est pas
    sur la Terre est ignorée.
  - **Aucune 1005 encore reçue** (base neuve) : la position est gardée et publiée, la base reste
    joignable par son nom, mais NEAR attend. `mh-poller` la fait entrer dans la minute où une 1005
    arrive à 500 m au plus. Si elle arrive plus loin, la base attend toujours, et le propriétaire
    corrige sa position ou demande à un opérateur.
  - Les deux coordonnées sont jugées ensemble, même si une seule change. Une coordonnée qui manque
    (`position_incomplete`) ou hors du globe (`position_invalid`) est refusée (400). Renvoyer la même
    position est toujours permis. Le 180e méridien et les pôles suivent la règle commune.
  - **Un opérateur ou un administrateur** enregistre la position qu'il veut, et peut faire entrer d'un
    clic une base en attente. Un retrait décidé par l'équipe reste, même quand la 1005 arrive.
  - Les bases déjà en service ne changent pas tant que leur propriétaire ne change pas leur position.

## 2. API

`PATCH /api/v1/bases/{mp}` et `POST /api/v1/bases/bulk` (dans `set`), opérateur au moins :

- `near_excluded` : `true` retire, `false` rend ;
- `near_reason` : avec `true` seulement. Absent, le motif en place est gardé ; vide, il est effacé.

`near` paraît sur la fiche, dans la liste (`GET /bases`) et, par nom de base, dans
`GET /bases-compact`, **seulement si quelque chose écarte la base** :
`{"excluded": bool, "reason": texte|null, "pending": texte|null, "excluded_at": date|null, "moved_at": date|null, "moved_state": texte|null, "reserved": bool}`.
`pending` dit qu'une base retirée attend le contrôle de sa position, et pourquoi : `owner_position`,
donnée par le propriétaire et pas encore confirmée ; `automatic_service`, base mise en service
automatiquement et pas encore contrôlée. `GET /pairing` nomme ces bases dans `near_pending`, et `GET /near`
les compte dans `bases.outside.pending`.
`moved_state` accompagne `moved_at` : `moved`, encore jugée déplacée ; `stable`, position de nouveau bonne,
retour seul au bout d'une heure ; `unknown`, position non contrôlée, elle ne reviendra pas seule.

Réponse à un changement :

- `caster_reloaded` : `true`, le caster a repris sa table ; `false`, le changement est enregistré mais
  **pas encore appliqué** (le hub réessaie seul). `caster_error` donne la raison à l'équipe, jamais à
  un propriétaire de base. Sans changement de NEAR, ces clés ne paraissent qu'en cas d'échec.
- `GET /api/v1/near/state` (opérateur) : `{"caster_pending": bool}`, vrai tant que le caster n'a pas
  repris la dernière table écrite.
- action groupée : `near: {"changed": [noms], "skipped": n}`. `changed` ne contient que les bases
  réellement changées : c'est la liste à renvoyer pour annuler. `skipped` : bases inconnues, relayées
  d'un autre caster ou archivées.

Le journal de modération garde l'auteur, la date, les bases et le motif (`base_near_exclude`,
`base_near_include`), et les actions du hub (`base_near_moved`, `base_near_restored`,
`near_reserved_cut`, sans auteur ; `base_near_pending` et `base_near_confirmed`, avec le compte qui a donné
la position ou remis la base en service, ou sans auteur si c'est la 1005 ou la surveillance qui la confirme). Une action groupée y tient en une ligne ; elle paraît aussi dans
l'historique de chaque base changée (`GET /bases/{mp}/events`).

## 3. Aperçu

`POST /api/v1/near/preview` refait le choix du caster, avec les positions en direct, avant et après le
changement demandé. Il n'écrit rien et ne rend que des nombres. `"single": true`, avec une seule base dans
`mountpoints`, donne l'effet d'un `PATCH` (qui lève un retrait d'office) ; sans cette clé, celui d'une
action groupée (qui ne le lève pas).

| Clé | Sens |
| --- | --- |
| `state`, `cause` | `ok` ; ou `unknown` et `caster` (injoignable), `stale` (relevé de plus de 30 s), `near_absent`, `table` (table illisible), `pending` (le caster n'a pas encore repris le dernier changement, ou le relevé date d'avant) |
| `selected`, `changed`, `skipped` | bases choisies, qui changeraient, laissées de côté |
| `still_out` | bases qui resteraient écartées (déplacées ou réservées) malgré « rendre » |
| `candidates_before`, `candidates_after` | bases connectées que NEAR peut choisir |
| `rovers.total` | rovers sur NEAR |
| `rovers.change`, `rovers.without_base` | recevraient une autre base ; n'en auraient plus |
| `rovers.unknown` | effet inconnu, dont `not_reproduced` : le calcul ne retrouve pas la base servie en ce moment |
| `rovers.beyond_alert`, `rovers.longest_km` | parmi ceux qui changent : au-delà de `alert_km` ; plus longue distance |
| `faithful` | `false` si une situation au moins n'est pas retrouvée : lire les nombres avec prudence |
| `truncated` | le relevé du caster est coupé : nombres partiels |

Quand tout le réseau est réservé, l'aperçu suit la liste de chaque compte, comme le caster : un compte
limité peut se retrouver sans base (`without_base`) alors que NEAR en garde d'autres. Un rover dont le
compte n'est pas reconnu est compté inconnu.

Juste après un changement, le caster a déjà déplacé les rovers mais ne le dit pas encore de ses bases :
l'aperçu répond `pending` quelques secondes.

« Inconnu » n'est jamais compté comme zéro. Quand `state` vaut `unknown`, `rovers`, `faithful`,
`candidates_before`, `candidates_after` et `hysteresis_m` sont nuls.

### Simuler l’arrêt d’une base

Sur la fiche d’une base locale non archivée, ouvrir **Réglages et accès** puis
**Simuler l’arrêt**. L’opérateur et l’administrateur peuvent refaire le calcul.
Un arrêt touche aussi les accès directs, qui continueraient à recevoir la base
lors d’un simple retrait de NEAR. Rien n’est appliqué, même après le calcul.

La fiche envoie cette demande à `POST /api/v1/near/preview`, avec la même limite
de fréquence que les autres aperçus.

```json
{"mountpoints":["B1"],"single":true,"near_excluded":true,"maintenance":true}
```

Le calcul compte les connexions servies par **B1** à cet instant. Il relit
`/net` en mémoire et rapproche chaque abonnement virtuel du relevé `/virtual`.
Ces deux lectures ne sont pas simultanées. Les clients présents dans le
relevé mais déjà partis de `/net` ne comptent plus. Les nouveaux clients
virtuels de B1 encore absents du relevé sont comptés parmi les cas indéterminés.
Le Hub ne consigne aucune nouvelle position. La réponse ne contient ni nom de
compte, ni identifiant de session, ni coordonnées.

| Champ | Interprétation |
|---|---|
| `direct` | La connexion demande B1 par son nom et perdrait sa source. |
| `fallback` | Le choix NEAR actuel est reproduit et une autre base est admissible, compte tenu des droits. |
| `without_base` | Aucune autre base n’est admissible pour cette connexion NEAR. |
| `unknown` | La connexion virtuelle ne peut pas être classée avec certitude. |
| `calculated_at`, `at` | Heure du calcul et heure du relevé du caster, en UTC. |
| `max_extra_km`, `longest_km` | Plus grand allongement individuel et plus grande distance après repli, arrondis au dixième de km. Ces maxima peuvent concerner deux mobiles différents. Sans repli les deux valeurs sont nulles. |
| `alert_km`, `beyond_alert` | Seuil du réseau et nombre de replis au-delà de cette distance. |

Une GGA absente, de qualité hors de l’intervalle 1 à 8, datée dans le futur
ou vieille de plus de 30 secondes (`position_max_age_s`)
rend la prévision individuelle indéterminée. La date de choix d’une base peut
changer sans nouvelle GGA. Une session non retrouvée, un compte inconnu, une
base actuelle non reproduite ou un mobile VBS utilisant B1 restent aussi
indéterminés. Pour un relevé périmé, tronqué ou en attente d’application, les
replis et les absences de solution ne sont pas chiffrés. Si `/net` échoue, même
le nombre de connexions directes est inconnu. Une valeur JSON `null` signifie
« inconnu », y compris lorsque la fiche l’affiche par un tiret.

La fiche signale quand il faut refaire le calcul. Un mobile peut se déplacer
ou une autre source s’arrêter entre le calcul et l’intervention. Même avec un
repli admissible, le mobile peut perdre son fixe RTK.

## 4. Bases réservées et comptes

- **Bases réservées une par une** : NEAR reste ouvert à tous et n'identifie personne. Il ne donne donc
  aucune base réservée, même à un compte qui y a droit : son rover la demande par son nom.
- **Tout le réseau réservé** : NEAR demande un compte. Avec `near_respect_rights: true` (configuration
  livrée, `deploy/caster/caster.yaml`), il ne lui donne que les bases de sa liste ; un compte de tout le
  réseau les a toutes. **Un compte qui n'a que `NEAR` ne reçoit rien** : lui ajouter ses bases, ou lui
  donner toutes les bases. Clé absente ou à `false` : NEAR choisit parmi toutes les bases, sans suivre
  la liste.
- `GET /api/v1/rover-accounts` donne `near_respects_rights` (`true`, `false`, ou `null` si la
  configuration du caster est illisible) et `summary.near_only`, le nombre de comptes actifs qui ont
  `NEAR` ou `NEAR4` dans leur liste mais aucune base locale.

Quand une base servie par NEAR n'est plus permise au rover (retirée, réservée, ôtée de son compte), le
caster passe à une autre base permise ; s'il n'y en a pas, il cesse l'envoi, connexion ouverte, et
reprend seul dès qu'une base redevient permise. C'est fait au rechargement avec la clé, en 15 secondes
au plus sans elle. Un rover à qui rien n'est envoyé est fermé au bout de `idle_max_delay` (60 secondes
dans la configuration livrée), puis se reconnecte.

Un caster pas encore mis à jour garderait sa base au rover : trente secondes après la réservation,
`mh-poller` coupe les sessions NEAR qui reçoivent encore une base réservée sans compte qui y donne droit
(`near_reserved_cut`). Avec le caster de ce dépôt, il n'a rien à couper.

## 5. Limites connues

- Sans position après un retrait d'office (contrôle éteint, ou calcul sans solution) : la base ne revient
  pas seule, et sa fiche le dit.
- « Annuler » après la remise d'une base déplacée la retire au nom de l'équipe : elle ne reviendra pas
  seule. L'écran le dit.
- Annuler une remise ne rend ni le motif ni la date d'origine.
- La règle des 500 m compare deux positions déclarées. L'exactitude de la 1005 elle-même est contrôlée par la
  surveillance (PPP, RTK entre bases), quand elle est allumée.
- Une base retirée par l'équipe, dont le propriétaire change ensuite la position sans 1005 connue, garde le
  motif de l'équipe : la vérifier avant de la rendre.
- Le conseil des rovers (`served_by_near`) ne connaît pas les bases que le moteur VBS écarte de son
  côté. Il ne connaît pas non plus le compte NTRIP du rover : quand tout le réseau est réservé, il peut
  conseiller une base hors de sa liste, que le caster ne lui donnera pas.

## 6. Écrans (Vigie)

- **Fiche d'une base, onglet « Réglages et accès »** : « Servie par NEAR » et « Utilisée par le VBS »,
  dans le même sens (allumé : la base sert ; la clé d'API `vbs_excluded` garde le sens inverse).
  L'interrupteur NEAR n'enregistre rien : il ouvre l'aperçu, avec le motif facultatif, et un bouton
  enregistre. Il est gris quand NEAR ne donnerait pas la base de toute façon : réservée, en
  quarantaine, archivée ou relayée. S'il ne reste aucune base à NEAR, une case à cocher est exigée.
- **Liste des bases** : une pastille par base, un filtre, et deux actions groupées, « servir par NEAR »
  et « retirer de NEAR ». L'aperçu porte sur les bases du moment du clic ; une base ajoutée ensuite
  n'est pas concernée.
- Après un enregistrement, **« Annuler ce changement » reste 30 secondes**. Un caster qui n'a pas repris
  sa table est dit : « Enregistré, pas encore appliqué ». L'avis reste jusqu'à ce que la table soit reprise,
  puis le dit et s'efface.
- **Base à valider** : NEAR la donne déjà, et sa position n'est pas surveillée ; la fiche dit les deux.
- **Position à contrôler** : la fiche dit « Pas encore dans NEAR : position à contrôler », pourquoi, et ce qui
  la fera entrer, ou que l'antenne est aussi jugée déplacée ; après une mise en service automatique, elle dit
  l'écart si la base est publiée à plus de 500 m de sa référence ; la liste a la pastille et le filtre. Le
  refus d'une position trop loin est dit dans la langue de la page.
- **Base réservée et retirée** (ou déplacée) : la fiche dit les deux, et les deux filtres la comptent.
- **Comptes NTRIP** : quand tout le réseau est réservé, la page dit que NEAR ne donne à un compte que les
  bases de sa liste, compte les comptes actifs qui ont NEAR sans aucune base, et la fiche d'un tel compte
  avertit pendant la saisie. Si le réglage du caster est éteint ou illisible, elle le dit à la place.
- Un propriétaire ou un lecteur voit l'état et le motif, sans pouvoir rien changer.

## 7. Essais

`make essai-arret-base` dans `c/rtkc-hub` lance trois bases et quatre mobiles
locaux. Le banc compare les abonnements avant et après simulation, puis coupe
la source. Il vérifie aussi qu’une relève récente sans nouvelle GGA ne rend pas
la position plus récente.

`make near-check` (calculs), `make check-position-proprietaire` (position du propriétaire et mise en
service automatique : hub, `mh-poller` et faux caster), `make fuzz-near`, `make near-valgrind`, et `make essai-near` : vrai
caster, hub, `mh-poller`, sources et rovers NTRIP sur 127.0.0.1. `make vigie-near-check` : les écrans, dans
Chromium, contre un faux hub sur 127.0.0.1.

## Réglage général

Dans Réseau › NEAR et VBS, le premier volet règle l’avance pour changer de base
(500, 1 000, 2 000 ou 5 000 m). À égalité exacte le rover conserve sa base.
La distance de signalement (20, 50 ou 100 km, ou la valeur d’origine) ne coupe jamais la liaison.
Le poller la relit à chaque tour. Les modifications partielles sont journalisées dans la même
transaction. Sans réglage, le fichier et la distance d’installation restent la référence.

Une lecture périmée après 30 s rend les nombres inconnus. Le dessin illustre deux distances
fictives. La médiane ne prend que les distances connues des rovers sur NEAR servis par une base.
Un réglage en attente garde sa valeur demandée. Le hub réessaie l’application au prochain passage.
Quand NEAR est éteint, le conseil indique directement la base. Les connexions existantes restent servies.

Comptes NTRIP sépare NEAR des noms de bases. Le compte peut copier le nom de la base servie
pour la sélectionner sur le rover. En cas d’arrêt de cette base, il ne recevra plus de corrections.
