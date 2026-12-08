# Contrat : filtres et conversions RTCM (`rtcm_filter`, NEAR4)

État : 03/12/2026. Servi par `src/rtcm/filtre.c` (choix par type), `src/rtcm/msm.c` (MSM7 vers
MSM4) et `src/ntrip/diffusion.c` (envoi aux rovers). Clés : [`caster-yaml.md`](caster-yaml.md)
§ `rtcm_filter`.

Sens donné par le propriétaire (02/12/2026) : « NEAR est la détection automatique de la base la
plus proche en messages MSM7 ; NEAR4 c'est la même chose mais en MSM4. » NEAR4 se choisit par la
GGA du rover, exactement comme NEAR ([`ntrip.md`](ntrip.md) § 2.3) ; seul le flux servi change.

**Sources.** Le comportement vient du caster en service lancé en **boîte noire** le 02/12/2026
(binaire de l'ancien caster, jamais ses sources) : une base envoie des trames, des rovers
reçoivent, le journal est lu. Environ 2 000 trames MSM y sont passées, faites par un générateur
d'essai (valeurs au hasard et toutes les bornes) ; tout ce qui suit a été vu, et ce caster rend
**les mêmes octets** sur toutes (vecteurs `tests/donnees/msm7-msm4.txt`, banc 12). La structure
des MSM vient de la norme RTCM 10403.3 (§ 3.5.6, champs DF393 à DF420), contrôlée avec le
décodeur libre pyrtcm 1.2.1 (BSD-3 ; outil d'essai, `tests/msm_pyrtcm.py`, rien n'en est repris
dans le C).

## 1. Quel rover est filtré

- `apply` est comparé au **point de montage demandé** par le rover : un point de montage virtuel
  (`NEAR4`, ligne STR au champ 12 ≠ 0, choix de la base par GGA comme NEAR) ou une base nommée
  (`BASE2`). Un rover d'un autre point de montage n'est pas filtré, même servi par la même base
  (un rover de `NEAR` servi par `BASE1` reçoit le MSM7 pendant qu'un rover de `NEAR4` reçoit le
  MSM4 ; un filtre sur `BASE1` ne touche pas les rovers de `NEAR` servis par `BASE1`).
- Le filtre est **pris à la connexion du rover et gardé jusqu'à sa fin** : un rechargement qui le
  change ou le retire ne touche que les rovers suivants (mesuré : rover de NEAR4 toujours servi en
  MSM4 après le retrait du filtre).
- La dernière 1005 ou 1006 de la base, envoyée d'abord à un rover d'un point de montage virtuel
  (`ntrip.md` § 2.3), part **sans filtre**, même si 1005 n'est pas dans `pass` (mesuré).
- L'ancien caster n'accepte qu'un `rtcm_filter`, qu'un `convert`, et exige `pass`. Ici : plusieurs
  éléments, à `apply` tous différents (deux éléments sur le même point de montage : configuration
  refusée) ; plusieurs `convert` (le premier qui cite un type l'emporte) ; `pass` facultatif. Un
  fichier accepté par l'ancien caster l'est ici avec le même sens.

## 2. Ce que reçoit un rover filtré

Pour chaque paquet de la base (découpage de [`ntrip.md`](ntrip.md) § 2.2) :

| Paquet | Reçu |
|---|---|
| trame d'un type de `pass` | telle quelle, **même au CRC faux** (mesuré : 1005 et 1033 au CRC faux passent) |
| trame d'un type de `convert` (et pas de `pass`), CRC juste | convertie (§ 3) ; si elle ne peut pas l'être : rien, ligne de journal (§ 4) |
| trame d'un type de `convert`, CRC faux | rien, sans ligne de journal |
| trame d'un autre type (MSM4, MSM5, MSM6 ou tout message absent des deux listes) | rien |
| octets hors trame | rien |

Un type à la fois dans `pass` et dans `convert` passe tel quel. Un MSM4 déjà émis par la base
n'est reçu que s'il est dans `pass` (l'exemple de `tests/donnees/exemple-complet.yaml` y met
1074, 1084, 1094, 1124). Un type de `convert` qui n'est pas un MSM7 convertible (1074, 1075,
1076, 1005, 1137…) n'est jamais converti : rien n'est reçu et la ligne de journal du § 4 est
écrite. Un paquet qui n'est pas reçu ne compte pas comme un envoi : un rover qui ne reçoit plus
rien est coupé après `idle_max_delay` (mesuré, `last_send: 4 seconds ago, max 3, dropping`).

## 3. Conversion MSM7 vers MSM4

### 3.1 Trames acceptées

MSM7 convertibles : **1077** (GPS), **1087** (GLONASS), **1097** (Galileo), **1107** (SBAS),
**1117** (QZSS), **1127** (BeiDou). **1137** (NavIC) ne l'est pas chez l'ancien caster (mesuré) : de même
ici. La trame est refusée (rien n'est envoyé, § 4) si :

- son message fait moins de 169 bits (en-tête et masques) ;
- satellites × signaux dépasse **64** (norme ; mesuré : 11 × 6 = 66 refusé, 1 × 32 et 32 × 2
  acceptés) ;
- son message est plus court que ses champs : 169 + Nsat × Nsig (masque des cellules)
  + 36 × Nsat + 80 × Ncell bits (mesuré : un octet de moins, refusé).

Acceptés : aucun satellite, aucun signal, masque de cellules vide (MSM4 d'en-tête seul) ; des
octets en trop après les champs (ignorés : le MSM4 n'a que ses champs).

### 3.2 Champs

| MSM7 | MSM4 | Règle |
|---|---|---|
| DF002 type | DF002 | type − 3 (1077 → 1074…) |
| en-tête (DF003 station, époque, DF393, DF409, 7 bits réservés, DF411, DF412, DF417, DF418), masques DF394, DF395, DF396 | mêmes champs | recopiés bit pour bit (bits réservés compris) |
| DF397 millisecondes entières (8 bits) | DF397 | recopié (255, « invalide », compris) |
| information étendue (4 bits ; GLONASS : canal DF419) | — | retirée |
| DF398 fraction de milliseconde (10 bits) | DF398 | recopié |
| DF399 vitesse grossière de phase (14 bits) | — | retirée |
| DF405 pseudo-distance fine, 20 bits, 2⁻²⁹ ms | DF400, 15 bits, 2⁻²⁴ ms | ÷ 32, arrondi § 3.3 |
| DF406 phase fine, 24 bits, 2⁻³¹ ms | DF401, 22 bits, 2⁻²⁹ ms | ÷ 4, arrondi § 3.3 |
| DF407 verrouillage étendu, 10 bits | DF402, 4 bits | § 3.3 |
| DF420 demi-cycle | DF420 | recopié |
| DF408 C/N0, 10 bits, 2⁻⁴ dBHz | DF403, 6 bits, 1 dBHz | ÷ 16, arrondi § 3.3 |
| DF404 vitesse fine de phase (15 bits) | — | retirée |

Ordre : en-tête, masques, puis par champ (tous les satellites, puis toutes les cellules), comme
dans tout MSM. Le message MSM4 a la longueur de ses champs arrondie à l'octet supérieur, bits de
bourrage à zéro ; le CRC-24Q est recalculé. Il est toujours plus court que le MSM7.

### 3.3 Arrondis, verrouillage et bornes (mesurés sur toutes les valeurs aux bornes)

- **Arrondi** : au plus proche, la moitié vers le haut : partie entière de `(2x + d) / 2d`
  (d = 32, 4 ou 16). Ainsi 16/32 → 1, −16/32 → 0, −48/32 → −1, 8/16 dBHz → 1.
- **Hors du champ : saturé** (**écart voulu**, décision du propriétaire du 03/12/2026). L'ancien caster
  tronque la valeur arrondie à la largeur du champ (complément à deux) : une mesure juste au-delà
  de la plage du MSM4 repart de l'autre bout, ou tombe sur la valeur réservée « invalide » ou
  « non calculé ». Ici, une mesure valide du MSM7 donne toujours une mesure valide du MSM4, la
  plus proche représentable ; une valeur réservée du MSM7 donne la valeur réservée du MSM4. Règle
  de la norme (RTCM 10403.3, DF400, DF401, DF403) : −2¹⁴ (DF400) et −2²¹ (DF401) sont réservés à
  « invalide », 0 (DF403) à « non calculé » ; ces valeurs disent au rover de ne pas employer la
  mesure, alors qu'ici la mesure existe et n'est fausse que d'au plus un pas MSM4 une fois
  saturée (les plages de DF405 et DF400, et de DF406 et DF401, sont les mêmes en millisecondes :
  seul l'arrondi au pas plus gros fait sortir les extrêmes). La saturation garde donc la mesure
  sans mentir sur sa validité ; « invalide » aurait jeté une mesure bonne.

  | Champ | Plage MSM7 | Plage MSM4 | Actuel (troncature) | Ici |
  |---|---|---|---|---|
  | DF405 → DF400 (÷ 32) | −524 287 à 524 287 ; −524 288 (−2¹⁹) « invalide » | −16 383 à 16 383 ; −16 384 « invalide » | 524 272 à 524 287 → 16 384, écrit −16 384 (« invalide ») ; −524 287 à −524 273 → −16 384 (« invalide ») | 524 272 et plus → 16 383 ; −524 273 et moins → −16 383 ; −2¹⁹ → −16 384 (inchangé) |
  | DF406 → DF401 (÷ 4) | −8 388 607 à 8 388 607 ; −8 388 608 (−2²³) « invalide » | −2 097 151 à 2 097 151 ; −2 097 152 « invalide » | 8 388 606 et 8 388 607 → 2 097 152, écrit −2 097 152 (« invalide ») ; −8 388 607 → « invalide » | 8 388 606 et plus → 2 097 151 ; −8 388 607 → −2 097 151 ; −2²³ → −2 097 152 (inchangé) |
  | DF408 → DF403 (÷ 16) | 1 à 1 023 (0,0625 à 63,94 dBHz) ; 0 « non calculé » | 1 à 63 dBHz ; 0 « non calculé » | 1 016 et plus (63,5 dBHz et plus) → 64, écrit **0** (« non calculé ») ; 1 à 7 (moins de 0,5 dBHz) → 0 | 1 016 et plus → **63** ; 1 à 7 → **1** ; 0 → 0 (inchangé) |
  | DF407 → DF402 | 0 à 1 023 | 0 à 15 | déjà borné à 15 (ci-dessous) | inchangé |
  | DF397, DF398, DF420, en-tête, masques | — | mêmes champs | recopiés | inchangé |

  Les 46 vecteurs de l'ancien caster (`tests/donnees/msm7-msm4.txt`, inchangés) diffèrent de ce caster
  sur exactement 144 pseudo-distances, 192 phases et 247 C/N0 de leurs cellules aux bornes ;
  `tests/test_msm.c` vérifie que l'ancien caster y a écrit la valeur tronquée, la remplace par la valeur
  saturée et compare tout le reste octet pour octet. Le banc 12 n'atteint pas ces valeurs
  (identique). `msm7_3` donne toujours le même MSM4 que `msm7_4` (§ 3.4), saturé lui aussi.
- **Verrouillage** : DF407 donne d'abord une durée minimale en ms (norme) : v pour v < 64 ;
  2ᵏ × (v − 32k) pour v de 64 à 703 (k = ⌊(v − 32)/32⌋) ; 2²⁶ ms pour 704 et au-delà (705 à 1023
  sont réservés). Puis DF402 = 0 sous 32 ms, k pour 2ᵏ⁺⁴ à 2ᵏ⁺⁵ ms, 15 à partir de 524 288 ms
  (mesuré sur les 1 024 valeurs : 63 → 1, 64 → 2, 447 → 13, 448 → 14, 480 → 15).

### 3.4 `msm7_3`

Chez l'ancien caster, `conversion: msm7_3` donne **le même MSM4** que `msm7_4` (mesuré : 1077 → 1074,
octets identiques), et seule la ligne de journal change (`MSM3`). Repris tel quel : un vrai MSM3
(DF398 seul par satellite, pas de C/N0) serait un écart, à décider par le propriétaire.

## 4. Journal

- Trame d'un type de `convert` qui ne peut pas être convertie : **une ligne par rover filtré**
  (comme l'ancien caster), niveau INFO : `127.0.0.1:41346 2 Unable to convert MSM7 packet to MSM4`
  (`MSM3` pour un `convert` `msm7_3`). **Écart voulu** (borne contre les entrées malveillantes) :
  au plus 16 de ces lignes par trame ; au-delà, une ligne de bilan `RTCM: unable to convert MSM7
  packet for 984 more clients of BASE1`. L'ancien caster écrit une ligne par rover : une source qui
  envoie des MSM7 illisibles à une base suivie par 10 000 rovers de NEAR4 lui ferait écrire
  10 000 lignes par trame. Sans effet tant que 16 rovers filtrés au plus suivent une base (banc).
- Le reste est inchangé : `RTCM: bad checksum!` (source), `resending N bytes`, et `RTCM: N packets
  sent, current one to K subscribers` compte tous les abonnés, filtrés ou non.

## 5. Écarts et constats

- **Écart voulu, à décider par le propriétaire** : chez l'ancien caster, quand deux filtres différents
  servent la même base (possible chez lui seulement après un rechargement : un rover garde
  l'ancien filtre, un nouveau prend le nouveau), une trame **convertie pour un rover est envoyée
  convertie aux rovers filtrés servis après lui, même si leur filtre ne la demande pas** (mesuré :
  1087 converti pour un rover de NEAR4 ancien filtre, reçu en 1084 par un rover de BASE1 dont le
  filtre ne cite que 1077 ; un type de `pass` de ce second filtre reste reçu tel quel). Ici chaque
  rover reçoit ce que son propre filtre demande. Le banc 12 n'envoie pas, après son rechargement,
  de type que seul l'ancien filtre convertit.
- **Constat hors de cette fonction** (non repris ici, à traiter à part) : chez l'ancien caster, un rover
  de NEAR ou NEAR4 dont la base n'a encore envoyé **aucune** 1005/1006 ne reçoit rien jusqu'à la
  première ; ce caster lui envoie le flux tout de suite. Le banc envoie toujours la 1005 d'abord.
- **Corrigé au passage** : les lignes `Reloading …` et `Removing …` du journal nomment les
  fichiers comme `caster.yaml` les écrit (`Reloading sourcetable-near4.dat`, `Reloading ./host.auth
  and source.auth`), comme l'ancien caster ; ce caster écrivait toujours `sourcetable.dat`,
  `host.auth`, `source.auth`.

## 6. Coût et bornes

- Rover sans filtre (tout caster sans `rtcm_filter`) : un test de pointeur de plus par paquet et
  par rover ; aucune copie, aucune allocation.
- Rover filtré : une lecture dans une table de 4 096 actions faite au chargement (4 Kio par
  filtre) ; la conversion est faite **une fois par paquet** quel que soit le nombre de rovers qui
  la demandent, dans un tampon de pile de 1 029 octets ; aucune allocation par paquet.
- Le message vient d'une source : chaque champ est lu avec sa borne, la longueur nécessaire est
  vérifiée en entier avant toute lecture (Nsat ≤ 64, Nsig ≤ 32, cellules ≤ 64), la sortie est
  bornée par son tampon. Essais : `tests/test_msm.c` (46 vecteurs de l'ancien caster octet pour octet,
  hors l'écart voulu de saturation du § 3.3 compté valeur par valeur ; saturation aux bornes de
  chaque champ et sur toute la plage ; verrouillage), cible de fuzz `fuzz_msm`, `tests/service.py` (instance
  « filtre »), banc 12.
