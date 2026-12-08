# Essai de bout en bout du repli VRS → base la plus proche (P2)

18 novembre 2026. Demande du propriétaire : un essai automatique qui prouve le repli vers la
base la plus proche (`NEAR`) quand la VRS refuse (zone retirée, base mise de côté, service
arrêté), puis le retour à la VRS ; branché dans `scripts/e2e.sh`, lancé à la demande.

**État : l'essai passe.** Sept minutes et demie (et 3 min 30 pour l'essai court à 1 Hz), sur le PC, sans rien télécharger.

```bash
scripts/e2e-repli-vrs.sh           # seul
E2E_REPLI=1 scripts/e2e.sh         # à la fin de l'essai de bout en bout
```

Sans `E2E_REPLI=1`, `scripts/e2e.sh` ne le lance pas : il ne tourne ni à chaque poussée ni
dans la CI, seulement à la demande et à l'intégration.

## Ce qui tourne

- **Un réseau simulé écrit en fichiers** par `gnss-sim network` : quatre bases (V1 à V4, en
  losange, liaisons de 8 km) et une station témoin W, sous la même atmosphère. Les mêmes
  fichiers à chaque lancement.
- **Le rejeu** (`gnss-vrs repetition rejeu --simule DOSSIER`) les publie au caster comme des
  bases en direct, **60 fois plus vite** : une époque de 30 s toutes les demi-secondes.
- **Le vrai caster** (l'ancien caster avec les patchs du hub) et **le vrai service VRS**
  (`gnss-vrs repetition reseau`), à la même horloge accélérée.
- **Un rover de contrôle** (`scripts/rover-repli-check.py`) : il s'abonne une seule fois au
  mountpoint VRS et note chaque seconde qui le sert, d'après la position de la dernière trame
  1005 : la station virtuelle, ou le nom de la base réelle. Une connexion fermée est un échec.
- **Un second rover sur `NEAR`**, à 0,9 km de la base V3.
- Sans back-office : quelques lignes du script tiennent le rôle du hub (lire la liste des
  bases mises de côté, marquer la table du caster, le faire recharger).

## Ce que l'essai prouve, seconde par seconde

Passage du 18 novembre (secondes du PC depuis le départ) :

| Seconde | Événement | Le rover est servi par |
| --- | --- | --- |
| 71 | réseau fixé | |
| 72 | le rover s'abonne | **VRS** |
| 100 | l'antenne de V3 monte de 20 cm | VRS |
| 102 | V3 mise de côté par ses voisines (règle `BASE`) | **V1**, même connexion |
| 106 | V3 marquée : le rover `NEAR` passe de V3 à V2 | V1 |
| 112 | V3 redescend ; revenue, puis réintégrée | V1 |
| 172 | le caster redemande la VRS | **VRS** (rover `NEAR` : de nouveau V3) |
| 200 | la position déclarée du témoin W devient fausse de 15 cm | VRS |
| 206 | le témoin retire sa zone (règle `TEMOIN`) | **V1**, même connexion |
| 240 | la position du témoin redevient juste ; zone rendue | V1 |
| 276 | le caster redemande la VRS | **VRS** |
| 282 | service VRS arrêté | **V1**, même connexion |
| 297 | service VRS relancé (il refixe le réseau) | V1 |
| 352 | le caster redemande la VRS | **VRS** |
| 375 | accroc : V1 reste connectée mais n'envoie pas une époque ; à 30 s, une époque refusée = 30 s sans époque valide : flux fermé | **V1** (déjà revenue), même connexion, dans la seconde |
| 443 | le caster redemande la VRS | **VRS** |
| 449 | fin : une seule connexion, aucun silence de plus d'une seconde | |

(Passage du 20 novembre, règle des 3 s ; les étapes 1 à 3 ne changent pas.)

Le script vérifie : la suite exacte VRS, V1, VRS, V1, VRS, V1, VRS, puis une autre base et VRS ; le repli en 15 s au plus après la coupure d'une base ; aucune coupure ; aucun
silence de plus de 15 s ; la cause de chaque repli dans le journal du service ; et que le rover
`NEAR` n'est plus servi par V3 tant qu'elle est marquée.

**Pourquoi le retour prend une minute** : après un refus, le caster ne redemande la VRS que
60 s plus tard. Le patch 0016 (#244) rend ce délai réglable.

## Ce qu'il a fallu écrire

- `--simule DOSSIER` (rejeu, jumeau, mobile) : lit le dossier d'un réseau de `gnss-sim
  network` à la place d'un jour téléchargé (stations et repères de `coordonnees.csv`,
  navigation de `brdc.nav`, aucune antenne calibrée). Essai
  `un_reseau_simule_se_lit_dans_son_dossier`.
- `--declarer STATION:début:montée_m` (rejeu) : la station déclare une position fausse à
  partir d'un instant, sans que son antenne bouge. Essai
  `la_position_declaree_monte_a_l_instant_demande`.
- Le rover de contrôle peut avancer (`nord=M_PAR_S`).
- L'appel dans `scripts/e2e.sh`, tout à la fin, derrière `E2E_REPLI=1` (accord du
  propriétaire du 18/11 ; loin des lignes de #174, #85, #229 et #111).

## Ce que l'essai a fait trouver

1. **Le caster gardait le rover sur une base mise de côté.** Marquer la base `no-near` ne
   suffisait pas : le caster garde la base courante tant qu'elle est la plus proche. Corrigé
   par le patch 0017 (PR #254) ; l'essai échoue avec le caster d'avant, passe avec le patch.
2. **Un rover immobile attend deux minutes.** Le caster ne recalcule la base d'un rover qui ne
   bouge pas, et ne redemande pour lui la VRS, que toutes les deux minutes. Dans l'essai les
   deux rovers avancent (1,2 et 2 m/s). C'est le défaut que lève le patch 0016 (#244).
3. **Une base mise de côté peut ne jamais revenir seule.** Avec V3 laissée 25 s en hauteur
   (25 minutes de données), le suivi s'est perdu avant sa descente : elle est restée de côté
   (« jusqu'à la décision de l'administrateur »), comme le dit #248. L'essai la redescend au
   bout de 12 minutes de données.
4. **La station témoin ne voit pas vite un vrai déplacement.** Antenne du témoin montée de 50 cm
   d'un coup ou de 18 cm par pas : il ne fixe plus, ou sa solution ne glisse que de 3 cm en
   35 minutes. Base du bord du réseau montée de 20 cm : la station virtuelle au témoin est
   bien fausse de 12 cm, mais la **solution du témoin** ne bouge que de quelques millimètres
   (une première version de ce rapport disait à tort que la station virtuelle ne bougeait
   pas). Cause : le filtre du témoin suppose une position constante et, après quelques heures,
   ne laisse plus entrer un écart nouveau. **Cela vaut aussi sur le vrai réseau**, ce n'est
   pas un effet du simulateur : voir `docs/vrs/station-temoin.md`, « Face à un vrai
   déplacement ». L'essai déclenche donc la règle `TEMOIN` par une position **déclarée**
   fausse, que le témoin voit en 6 s. Le chemin « retrait de zone → repli → retour » est
   prouvé ; la sensibilité du témoin, non.

## Limites

- Réseau simulé, pas de vraies bases ; rien sur le serveur d'essai, la station d'essai, crtk.net ni RESIF.
- Horloge 60 fois plus rapide : les durées de la surveillance (2,5 minutes, 30 minutes) sont
  des durées de données ; les délais du caster (une minute) sont des secondes du PC.
- Le rôle du hub est tenu par le script (voir #254 pour ce qui est essayé côté hub).
- Programmes compilés en mode test (`target/debug`, comme les appelle `scripts/e2e.sh`) : l'essai
  complet à 30 s passe aussi (449 s, 20/11). L'essai court à 1 Hz, lui, ne passe pas en mode
  test : rejoué 60 fois plus vite, le service y prend 830 s de données de retard et n'atteint pas
  l'accroc à temps. `scripts/e2e.sh` le lance donc avec les programmes optimisés (construits juste
  avant). Le `scripts/e2e.sh` complet (base de données, hub) n'a pas été lancé : seule sa
  dernière étape a été reproduite à l'identique.
- Époques refusées à un rover déjà servi : voir « Époques refusées ».

## Époques refusées : le flux est fermé après 3 s sans époque valide (19 novembre)

Avant : un rover déjà servi dont l'époque était refusée (règles `HORS`, `OUVERT`, `PEU`)
gardait sa connexion, et le service ne lui envoyait plus rien. Le caster ne renonçait à ce flux
muet qu'au bout de 60 s (`source_read_timeout`) : le rover restait tout ce temps sans
corrections. Les zones retirées (`TEMOIN`, `BASE`) fermaient déjà le flux.

Maintenant (décisions du propriétaire, 19/11) : le seuil est en **secondes**. À une époque
refusée, le flux est fermé si la dernière époque valide servie à ce rover date d'au moins
**3 s** (`--refus-avant-renvoi-s`, réglable ; 0 : dès le premier refus). Donc :
- à **1 Hz**, à la troisième époque refusée de suite ; un accroc d'une ou deux époques ne
  renvoie pas le rover sur la base la plus proche (où il resterait au moins une minute, le
  temps que le caster redemande la station virtuelle) ;
- à **30 s**, dès la première époque refusée (30 s sans époque valide).

Une époque servie devient la dernière valide ; une époque sans décision ne change rien ; une
zone retirée ferme toujours le flux tout de suite. Aucun changement du caster. (Une première
version comptait des époques, 3 de suite : 90 s à 30 s, plus que les 60 s du caster.)

### Mesures (même script, même caster ; seul le service change)

**À 30 s** (essai complet, étape 4 : V1 reste connectée mais n'envoie pas une époque,
`--silences`) :

| Service | Une époque refusée au rover |
| --- | --- |
| règle « 3 époques » | flux gardé, rover sans corrections pour cette époque ; l'essai échoue (« rover toujours sur la VRS ») |
| **règle « 3 s »** | « 30 s sans époque valide » : flux fermé, rover servi par la base proche **dans la seconde** ; l'essai passe en entier (449 s) |

**À 1 Hz** (essai court, `E2E_REPLI_PAS=1`, 213 s) :

| Étape | Règle « 3 s » | Règle « 3 époques » |
| --- | --- | --- |
| accroc : V1 muette une époque (une époque refusée) | rover resté sur la VRS | idem |
| V1 coupée 30 s | flux fermé après 3 s sans époque valide (trois époques), repli en 1 s | idem (même comportement à 1 Hz ; seul le message diffère) |

Avant toute règle (19/11 matin) : V1 muette 50 s à 30 s → rover **60 s** sans corrections.

Essais unitaires : `une_epoque_refusee_renvoie_le_rover_aussitot`,
`trois_secondes_sans_epoque_valide_ferment_le_flux` (1 Hz : accroc gardé, troisième refus
fermé ; 30 s : premier refus fermé), `une_periode_de_silence_couvre_sa_seule_station` (rejeu).

### Ce qu'il a fallu ajuster dans le banc

- **`--silences STATION:début:durée`** (rejeu) : la base reste connectée mais n'envoie pas ses
  époques. Une coupure (`--coupures`), elle, coûte aussi la reconnexion au caster et au service :
  à 60 fois la vitesse, une coupure d'une seconde faisait perdre au service des dizaines
  d'époques à 1 Hz, et trois à 30 s ; ce n'était plus un accroc.
- **Attente du service à 1 Hz** : le service attend une base en retard 2 s de données ; à 60 fois
  la vitesse, cela fait 33 ms du PC, moins que les à-coups du PC chargé (mesures d’un agent en
  même temps) : des époques étaient refusées sans accroc. L'essai à 1 Hz lui laisse 60 s de
  données (`--attente-s 60`), une seconde du PC. En service réel, les 2 s sont des secondes
  vraies.
