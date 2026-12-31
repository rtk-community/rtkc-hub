# R9. Données de post-traitement (PPK) — RINEX de la base

**Objet.** Le besoin principal de la photogrammétrie par drone et des relevés sous couvert : après
coup, obtenir les observations de la base pour la période du vol ou du relevé, avec sa coordonnée de
référence, pour calculer en PPK.

## Points d'accès (niveau `device`, portée `files:request`)

1. `POST /api/v1/rover/rinex` avec `Idempotency-Key` (UUID) :

```json
{ "mountpoint": "CT01", "from_utc": "2026-11-02T07:30:00Z", "to_utc": "2026-11-02T08:30:00Z",
  "interval_s": 1, "systems": ["GPS", "GAL", "GLO", "BDS"], "format": "rinex3" }
```

   → `202` `{ "job_id": "…", "state": "queued", "poll_after_s": 10 }`. Même clé et même corps =
   même travail (document 6 des stations). Un seul calcul RINEX de rover à la fois sur le hub.
   Les autres restent en `queued` sans retenir de connexion. Le portail du back-office prend le même
   tour : s'il attend, il passe entre deux travaux de rovers. Cette file est indépendante du PPK.

2. `GET /api/v1/rover/rinex/{job_id}` → `queued`, `running`, `done`, `failed`, `partial`.
3. `GET /api/v1/rover/rinex/{job_id}/files` → liens de téléchargement temporaires (24 h) vers :
   observations RINEX 3, navigation, et un **reçu** JSON.

## Le reçu

```json
{
  "mountpoint": "CT01", "from_utc": "…", "to_utc": "…", "interval_s": 1,
  "coverage_pct": 99.6, "gaps": [{ "from_utc": "…", "to_utc": "…" }],
  "reference": { "frame": "ITRF2020", "epoch": 2026.84, "generation": 3,
                 "x_m": "…", "y_m": "…", "z_m": "…", "antenna_height_m": 0.0, "antenna_type": "…" },
  "sha256": { "obs": "…", "nav": "…" },
  "generator": "rtkc-hub <version>"
}
```

La coordonnée de référence **est** donnée ici : sans elle, un calcul PPK est impossible. C'est la
coordonnée publique que la base diffuse déjà dans sa 1005/1006 ; le repère et l'époque sont ceux du
registre du hub. Le reçu RINEX et le résumé PPK donnent un seul objet
`reference`, avec les coordonnées actuelles. Si une génération de référence a commencé
après le début de la période, même après sa fin, l'objet contient aussi `changed_since: true`
et `changed_at` (date UTC du dernier changement). La note rappelle quelle référence a servi.
Ces deux champs sont absents si aucun changement ultérieur n'est enregistré.

Dans le reçu, `interval_s` et le calcul de couverture suivent le pas demandé. L’en-tête et le
nom du fichier indiquent le pas observé. Une baisse du verrouillage entre deux observations
du même signal est reportée sur la première phase disponible. Une reprise dont la durée atteint
déjà le palier précédent peut passer inaperçue.

## Règles

- Période : 24 h au plus par demande ; les données ne remontent pas au-delà de la rétention de
  l'opérateur (par défaut 30 jours, à décider ; volume indicatif ≈ 1 Go par base et par mois à 1 s).
- Taille : 14 400 époques au plus par demande, soit 4 h à 1 s ou 24 h à 6 s. Au-delà, refus
  `422 rinex_too_large` ; le message donne la durée et le pas possibles. Pour 24 h à 1 s, faire six
  demandes de 4 h. Sans `interval_s`, le pas est de 1 s jusqu'à 4 h et de 30 s au-delà.
- Bases réelles seulement (pas de RINEX d'une base virtuelle dans cette version).
- Quotas : 20 demandes par jour et par appareil (R11).
- Une base peut être arrêtée (réglage par base, tenu par l'administrateur du hub) : ses mesures ne sont
  ni enregistrées ni remises, refus = `403 rinex_not_allowed`, y compris pour les fichiers d'un RINEX
  déjà préparé ; un calcul PPK déjà fini reste lisible 24 h. Un travail qui attendait passe en `failed`, avec la raison. Le même code répond quand le
  propriétaire refuse seulement les rovers (`bases.rinex_allowed`).
- L'administrateur peut effacer les mesures gardées : un travail fini expire alors avant ses 24 h. Il garde
  son état, `error` dit « expiré… », et ses fichiers répondent `410 file_expired` : refaire une demande.

## Service de calcul PPK (ajouté le 4/11)

L'application dépose le **journal brut du rover** (RTCM 3 tel que le récepteur l'a produit : MSM
et éphémérides, 32 Mio au plus, 6 h au plus) et nomme la base ; le hub l'apparie aux
observations archivées de cette base et rend, époque par époque, la position du rover par ligne
de base (ambiguïtés fixées ; `crate::ppk`, moteur `gnss-engine::baseline` en mode cinématique).

```
POST /api/v1/rover/ppk?mountpoint=XXXX[&q=1500][&near=2026-12-24]
                                                      corps : le journal ; Idempotency-Key (UUID)
→ 202 { "job_id", "state": "queued", "positions_url", "poll_after_s": 10, … }
GET  /api/v1/rover/ppk/{job}                          état ; une fois `done` ou `partial` : `summary`
GET  /api/v1/rover/ppk/{job}/positions.csv            utc, unix_s, lat_deg, lon_deg, h_ell_m, x_m,
                                                      y_m, z_m, status (fixed|float), sigma_e_m,
                                                      sigma_n_m, sigma_u_m, n_sat, ratio
```

- `q` : densité de la marche aléatoire de position (m²/s) ; `0` pour un rover immobile (levé
  statique), défaut 1 500 (vol).
- `near` (facultatif) : date de l'enregistrement, `AAAA-MM-JJ` ou secondes Unix. Un journal RTCM 3 ne
  porte que l'heure dans la semaine, jamais la semaine. Date illisible ou dans le futur : `400
  invalid_near`. **À donner dès que l'application connaît la date**, surtout pour un journal de plus
  d'une semaine ou sans éphémérides.
- Date retenue : celle de `near` ; sinon la semaine lue dans le journal (éphémérides 1019, 1042, 1044,
  1045, 1046, messages datés 1013 et 1029 ; il en faut au moins deux d'accord) ; sinon la dernière
  semaine écoulée. `summary.date` la donne : `start_utc` (première mesure), `source` (`demande`,
  `journal` ou `supposée`) et, si elle est supposée, `note`. Un échec dit aussi la date et sa source
  dans `error`.
- `near` et le journal se contredisent : `failed`. Mesures du rover ou de la base qui ne correspondent
  pas à la position des satellites à cette date : `failed`, sans aucune position ; la distance entre le
  rover et la base n'y joue pas. Trop peu de satellites, ou aucune éphéméride, pour vérifier une date que
  le journal ne porte pas : `failed` aussi.
- Journal enregistré autour d'un changement de semaine GPS, qui en admet deux : la seconde est essayée,
  puis la première si la seconde ne donne rien de sûr ; l'erreur nomme les deux dates essayées.
- Position vérifiée à chaque époque par les distances mesurées (code), comparées à celles de la base. Elle
  est retirée de `positions.csv` si ces distances la démentent (satellite défaillant, ou coordonnée de la
  base très fausse), ou si trop peu de satellites, ou mal répartis, permettent de la vérifier : il en faut
  au moins un de plus que pour un calcul de position, donc jamais quatre seulement. `summary.withdrawn`
  compte ces époques (absent s'il n'y en a pas) et `summary.last_error` dit la dernière raison. Aucune
  position gardée : `failed`. Après une position démentie, le calcul repart à neuf ; il peut alors manquer
  de satellites, et ces époques comptent dans `errors`.
- Précision vérifiée aussi. Une position n'est `fixed` que si, sans n'importe lequel des satellites, les
  distances mesurées des autres la redonnent à 10 m près, avec des satellites assez bien répartis. Sinon
  elle est rendue `float`, avec des `sigma_*_m` élargis à ce que ces distances permettent.
  `summary.downgraded` compte ces époques (absent s'il n'y en a pas).
- Limites, d'après nos simulations et sans garantie. Une distance mesurée ne vérifie pas le centimètre.
  Avec un seul satellite défaillant, une position `fixed` peut encore être fausse de dix à vingt-cinq
  mètres, surtout pour un petit défaut (8 à 20 m) ; une position `float`, d'environ 700 m, et ses sigma le
  montrent en général. Avec deux satellites défaillants à la fois et peu de satellites, une position
  `fixed` peut être fausse de plusieurs centaines de mètres avec un sigma d'environ 1 cm, et une position
  `float` de plusieurs kilomètres.
- Ce que ces vérifications coûtent à un bon journal, par satellites reçus. Simulation : 40 journaux de
  10 minutes par ciel, une époque toutes les 10 s, base à 5 km, tirés après le choix des seuils. Un ciel
  mal réparti le reste souvent : la perte touche peu de journaux, mais presque en entier.

  | Satellites | Positions retirées, en moyenne | Journaux qui en perdent plus de la moitié | Journaux qui les perdent toutes | État `fixed` perdu (codes bruités de 0,3 m / de 1 m) |
  | --- | --- | --- | --- | --- |
  | 5 GPS | 47 % | 14 sur 31 | 8 sur 31 | 100 % / 100 % (3 et 2 journaux fixés) |
  | 6 GPS | 11 % | 3 sur 39 | 0 | 19 % / 57 % |
  | 4 GPS + 3 Galileo | 7 % | 1 sur 39 | 0 | 9 % / 54 % |
  | 7 GPS | 3 % | 0 sur 40 | 0 | 9 % / 38 % |
  | 8 GPS | 2 % | 0 sur 40 | 0 | 5 % / 32 % |
  | 5 GPS + 3 Galileo | 1 % | 0 sur 39 | 0 | 0 % / 26 % |
  | 5 GPS + 4 Galileo | 0 % | 0 sur 40 | 0 | 0 % / 19 % |
  | 8 GPS + 6 Galileo | 0 % | 0 sur 40 | 0 | 0 % / 3 % |
  | ciel plein, GPS et Galileo | 0 % | 0 sur 40 | 0 | 0 % / 1 % |
  | quatre constellations | 0 % | 0 sur 40 | 0 | 0 % / 0 % |

  Quatre satellites : toutes les positions sont retirées. Cinq GPS : presque plus aucune position `fixed`.
  Les nombres de journaux sont ceux que l'ancien calcul rendait à 90 % au moins ; les autres sont écartés.
  Avec 5 GPS, les pertes varient beaucoup d'un tirage à l'autre (22 % et 47 % en moyenne sur deux séries).
  Le `fixed` perdu est une moyenne : avec 6 GPS et des codes bruités de 1 m, 9 journaux fixés sur 13 en
  perdent plus de la moitié ; 5 sur 24 avec 7 GPS, 4 sur 31 avec 8 GPS, 3 sur 5 avec 4 GPS + 3 Galileo.
- `summary` : époques du rover, de la base, appariées, résolues, fixées (`fixed_pct`), ligne de
  base, σ moyens des époques fixées, `reference` (coordonnée de la base, son point, source,
  génération, repère) ; les positions sont dans le repère de cette coordonnée.
- États : `queued`, `running`, `done` (une position rendue pour au moins 90 % des époques
  du rover ; ni retirée, ni en erreur : `done` dit combien de positions sont rendues, pas leur justesse), `partial`, `failed`
  (journal sans MSM, pas d'archive sur la période, aucune époque résolue…). Un seul calcul à la
  fois sur le hub : les autres attendent en `queued`. Un calcul interrompu par un redémarrage du hub
  passe en `failed` : déposer à nouveau le journal, avec une nouvelle `Idempotency-Key`.
- Mêmes règles que le RINEX : bases réelles de ce caster, non arrêtées
  (`403 rinex_not_allowed`), archive activée (`503 rinex_unavailable`), **20 par jour et par
  appareil**, idempotence par `Idempotency-Key` (même corps et même `near` : même travail, `Idempotent-Replayed:
  true` ; autre corps ou autre `near` : `422 idempotency_conflict`), `413 log_too_large`.
- Données personnelles : le journal du rover décrit sa trajectoire ; il n'est lu que pour ce
  calcul, gardé 24 h après la fin du calcul avec les fichiers du travail (puis effacé), jamais en
  base de données ; le hub ne l'exploite pour rien d'autre. Un calcul qui n'a pas pu finir (base de
  données injoignable) passe en `failed` 24 h après le dépôt, et ses fichiers partent aussitôt. Le
  passage a lieu une fois par heure. Supprimer le compte ou effacer l'appareil (R10) efface
  aussitôt ces fichiers.
- Vérifié dans `scripts/e2e.sh` (`scripts/rover-ppk-check.py`) : rover simulé sur un cercle de
  20 m à 120 m de la base, 90 s enregistrées, positions sur le cercle au centimètre, plus de la
  moitié fixées.

En ligne de commande : `gnss-ppp ppk --base <rtcm> --rover <rtcm> [--base-pos x,y,z] [--q …]
[--csv …]` fait le même calcul depuis deux fichiers.

## Côté hub

**Implémenté le 2/11** :

- **Archive** (`crates/hub/src/archive.rs`) : le contrôle qualité (`gnss-qc`), qui lit déjà chaque
  flux, écrit les octets reçus des bases locales en fichiers horaires
  `<HUB_ARCHIVE_DIR>/<base>/AAAAMMJJ/HH.rtcm3`, purgés au-delà de `HUB_ARCHIVE_DAYS` jours
  (**0 par défaut : désactivée**, au choix de l'opérateur ; ≈ 145 Mo par base et par jour à 1 Hz,
  mesuré le 6/11). Les heures closes depuis plus de deux heures sont compressées en
  `HH.rtcm3.gz` (`HUB_ARCHIVE_GZIP=1` par défaut). Les lectures prennent les deux formes.
- **Travaux** (`crates/hub/src/api/rover_rinex.rs`) : routes ci-dessus ; idempotence par
  `Idempotency-Key` (même clé et même corps : même travail, `Idempotent-Replayed: true` ; corps
  différent : `422 idempotency_conflict`) ; période de 24 h au plus, dans la rétention ; pas de 1 à
  60 s ; systèmes GPS, GLO, GAL, BDS, QZS ; 20 demandes par jour et par appareil ; `403
  rinex_not_allowed` si la base est arrêtée (`bases.enregistrement`) ou fermée aux rovers (`bases.rinex_allowed`) ; `503 rinex_unavailable` si
  l'enregistrement est arrêté sur le hub (réglage de Vigie, sinon `HUB_ARCHIVE_DAYS`). Conversion par le décodeur MSM et l'écrivain RINEX 3.04 de `gnss-engine`.
  État `done` (couverture ≥ 99 %) ou `partial` ; fichiers gardés 24 h ; travaux interrompus par un
  redémarrage marqués en échec.
- **Reçu** : `reference.point` = `ARP` (la coordonnée diffusée en 1005/1006), ou `apc_l1` si la référence
  est au centre de phase L1, et sa génération. Une référence au repère au sol est ramenée à l'ARP ; sans
  hauteur d'antenne, `reference.point` = `marker`, les coordonnées sont `null` et `reference.note` dit
  pourquoi (le PPK, lui, est refusé) ;
  `frame` laissé vide : le hub ne qualifie pas le repère ni l'époque de cette coordonnée (à
  renseigner quand le registre des références le fera). La hauteur d'antenne n'est pas appliquée
  (règle du document 12 des stations : pas de double application) ; le type d'antenne vient des
  métadonnées déclarées par la station.
- Téléchargement : `GET …/files/{obs.rnx|nav.rnx}` avec le jeton de l'appareil (pas de lien signé).
- Vérifié dans `scripts/e2e.sh` : RINEX de 2 minutes de la base servie, empreintes du reçu,
  nombre d'époques, systèmes filtrés, idempotence.
