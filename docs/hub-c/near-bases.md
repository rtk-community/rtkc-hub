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

- **Antenne déplacée** : la même condition que les autres actions de la surveillance (verdict
  « déplacée », confiance de 0,8 au moins, trois positions au moins, aucun mouvement attendu ni commun
  au réseau). L'état « dégradée » n'entre pas en compte : il sert aussi aux bases muettes.
- **Garde-fou** : si deux bases au moins, et plus d'un quart de celles dont la position est contrôlée,
  sont dites déplacées à la fois, le calcul est plus suspect que les antennes. Rien n'est retiré, et
  une alerte `near:antennes` s'ouvre.
- Une base **sans contrôle de position** (`ppp_enabled` et `rtk_enabled` éteints) n'est jamais retirée
  d'office : le hub ne peut pas savoir si elle a bougé.
- Un opérateur qui rend une base encore jugée déplacée la verra ressortir au passage suivant.
- **Tout le réseau réservé** : la marque des bases retirées reste posée.

## 2. API

`PATCH /api/v1/bases/{mp}` et `POST /api/v1/bases/bulk` (dans `set`), opérateur au moins :

- `near_excluded` : `true` retire, `false` rend ;
- `near_reason` : avec `true` seulement. Absent, le motif en place est gardé ; vide, il est effacé.

`near` paraît sur la fiche, dans la liste (`GET /bases`) et, par nom de base, dans
`GET /bases-compact`, **seulement si quelque chose écarte la base** :
`{"excluded": bool, "reason": texte|null, "excluded_at": date|null, "moved_at": date|null, "reserved": bool}`.

Réponse à un changement :

- `caster_reloaded` : `true`, le caster a repris sa table ; `false`, le changement est enregistré mais
  **pas encore appliqué** (le hub réessaie seul). `caster_error` donne la raison à l'équipe, jamais à
  un propriétaire de base. Sans changement de NEAR, ces clés ne paraissent qu'en cas d'échec.
- action groupée : `near: {"changed": [noms], "skipped": n}`. `changed` ne contient que les bases
  réellement changées : c'est la liste à renvoyer pour annuler. `skipped` : bases inconnues, relayées
  d'un autre caster ou archivées.

Le journal de modération garde l'auteur, la date, les bases et le motif (`base_near_exclude`,
`base_near_include`), et les actions du hub (`base_near_moved`, `base_near_restored`,
`near_reserved_cut`, sans auteur).

## 3. Aperçu

`POST /api/v1/near/preview` refait le choix du caster, avec les positions en direct, avant et après le
changement demandé. Il n'écrit rien et ne rend que des nombres.

| Clé | Sens |
| --- | --- |
| `state`, `cause` | `ok` ; ou `unknown` et `caster` (injoignable), `stale` (relevé de plus de 30 s), `near_absent`, `table` (table illisible) |
| `selected`, `changed`, `skipped` | bases choisies, qui changeraient, laissées de côté |
| `still_out` | bases qui resteraient écartées (déplacées ou réservées) malgré « rendre » |
| `candidates_before`, `candidates_after` | bases connectées que NEAR peut choisir |
| `rovers.total` | rovers sur NEAR |
| `rovers.change`, `rovers.without_base` | recevraient une autre base ; n'en auraient plus |
| `rovers.unknown` | effet inconnu, dont `not_reproduced` : le calcul ne retrouve pas la base servie en ce moment |
| `rovers.beyond_alert`, `rovers.longest_km` | parmi ceux qui changent : au-delà de `alert_km` ; plus longue distance |
| `faithful` | `false` si une situation au moins n'est pas retrouvée : lire les nombres avec prudence |
| `truncated` | le relevé du caster est coupé : nombres partiels |

« Inconnu » n'est jamais compté comme zéro. Quand `state` vaut `unknown`, `rovers`, `faithful`,
`candidates_before`, `candidates_after` et `hysteresis_m` sont nuls.

## 4. Base devenue réservée

Le caster garde sa base à un rover déjà servi tant qu'il n'en trouve pas d'autre. Trente secondes
après la réservation, `mh-poller` coupe donc les sessions NEAR qui reçoivent encore une base réservée
sans compte qui y donne droit. Les autres sessions ne sont pas touchées, y compris celles qui
demandent la base par son nom avec un compte autorisé.

Sur un NEAR ouvert, le caster ne vérifie aucun identifiant : personne n'y a de droit prouvé, donc
toute session qui reçoit encore la base est coupée.

## 5. Limites connues

- Base retirée (non réservée) quand il n'en reste aucune autre : les rovers déjà servis la gardent
  jusqu'à leur prochaine connexion. Le hub ne les coupe pas.
- Contrôle de position éteint après un retrait d'office : la base ne revient pas seule.
- Annuler une remise ne rend ni le motif ni la date d'origine.
- Le conseil des rovers (`served_by_near`) ne connaît pas les bases que le moteur VBS écarte de son
  côté.

## 6. Écrans (Vigie)

- **Fiche d'une base, onglet « Réglages et accès »** : « Servie par NEAR » et « Utilisée par le VBS »,
  dans le même sens (allumé : la base sert ; la clé d'API `vbs_excluded` garde le sens inverse).
  L'interrupteur NEAR n'enregistre rien : il ouvre l'aperçu, avec le motif facultatif, et un bouton
  enregistre. Il est gris quand il ne pourrait rien changer : base réservée, en quarantaine, archivée,
  relayée, ou antenne déplacée dont la position est encore contrôlée. S'il ne reste aucune base à
  NEAR, une case à cocher est exigée.
- **Liste des bases** : une pastille par base, un filtre, et deux actions groupées, « servir par NEAR »
  et « retirer de NEAR ». L'aperçu porte sur les bases du moment du clic ; une base ajoutée ensuite
  n'est pas concernée.
- Après un enregistrement, **« Annuler ce changement » reste 30 secondes**. Un caster qui n'a pas repris
  sa table est dit : « Enregistré, pas encore appliqué ».
- **Base à valider** : NEAR la donne déjà, la fiche le signale.
- **Comptes NTRIP** : NEAR ne suit pas la liste de bases d'un compte. La page le dit seulement quand
  tout le réseau est réservé : sinon NEAR ne donne que des bases ouvertes à tous.
- Un propriétaire ou un lecteur voit l'état et le motif, sans pouvoir rien changer.

## 7. Essais

`make near-check` (calculs), `make fuzz-near`, `make near-valgrind`, et `make essai-near` : vrai
caster, hub, `mh-poller`, sources et rovers NTRIP sur 127.0.0.1. `make vigie-near-check` : les écrans, dans
Chromium, contre un faux hub sur 127.0.0.1.
