# Point de la position de référence d'une base (hub C)

La position de référence d'une base (`bases.ref_x/y/z`) se rapporte à un **point** :

| `bases.ref_point` | Point |
|---|---|
| `arp` | ARP, point de référence de l'antenne (sa base) |
| `apc_l1` | centre de phase L1, quelques centimètres au-dessus de l'ARP |
| `marker` | repère au sol, sous l'antenne |
| vide | déduit de l'antenne annoncée : antenne nulle (`ADVNULLANTENNA`) → centre de phase L1, sinon ARP |

`bases.arp_height_m` est la hauteur de l'ARP au-dessus du repère au sol, positive vers le haut.

Un message 1005 ou 1006 porte la position de l'ARP. Le hub ne donne **jamais** le repère au sol pour
l'antenne : il ajoute la hauteur, ou il refuse et le dit.

## Règle

`ARP = repère au sol + hauteur × verticale`, la verticale étant la normale à l'ellipsoïde GRS80 au
point : `(cos φ cos λ, cos φ sin λ, sin φ)`, φ latitude géodésique.

La hauteur est jugée sûre si elle est renseignée et comprise entre 0 et 100 m (bornes de
`PATCH /bases/{mp}`). Une hauteur de 0 est une déclaration valable : antenne posée sur le repère.

| Référence | Hauteur | Ce qui sort |
|---|---|---|
| ARP | peu importe | inchangé |
| centre de phase L1 | peu importe | inchangé (convention de l'antenne nulle), le point est annoncé |
| repère au sol | sûre | ramenée à l'ARP |
| repère au sol | absente ou incertaine | **refus**, avec la raison |

## Où elle s'applique

- **Relais** (`position_from_reference`). Sans hauteur sûre, le relais ne publie rien : statut
  « en attente : référence au repère au sol et hauteur d'antenne inconnue… », alerte
  `transform:<cible>`. S'il tournait déjà, il garde la dernière position valable et le dit dans son
  statut et par la même alerte. Un changement de point ou de hauteur est pris en 5 s environ, sans
  coupure.
- **Contenu de la 1006.** Quand la source émet une 1006 et que la référence vient du repère au sol, la
  hauteur du message est remplacée par celle qui a servi au calcul : position moins hauteur redonne le
  repère. Une 1006 porte au plus 6,5535 m ; au-delà, le relais émet une 1005, jamais une hauteur
  tronquée. Pour une référence à l'ARP ou au centre de phase, la hauteur de la source est gardée.
- **Adoption de la moyenne PPP.** La moyenne garde le point de la référence en place. Elle est refusée
  (409, rien de changé) si l'une est au repère au sol et l'autre non, ou si rien ne dit que la moyenne
  y est ramenée (antenne sans modèle ANTEX, hauteur manquante). Le contrôle de la diffusion compare la
  1005 lue à l'ARP attendu.
- **Correction automatique de la surveillance.** Même refus. Les solutions RTK et réseau ne disent pas
  leur point : elles ne corrigent pas une référence au repère au sol. Le verdict et l'alerte restent.
- **RINEX.** Coordonnées ramenées à l'ARP ; sans hauteur sûre, aucune coordonnée (zéros dans
  l'en-tête, `null` dans le reçu) et la raison dans `reference.note`. `reference.point` dit le vrai
  point : `ARP`, `apc_l1` ou `marker`.
- **PPK.** Base à l'ARP ; sans hauteur sûre, le calcul est refusé (`failed`, avec la raison).
- **Position lue dans le flux.** `reset_reference`, et la première 1005 d'une base sans référence,
  donnent une position d'antenne : un point `marker` resté de l'ancienne référence est effacé, sauf si
  `ref_point` est donné dans la même demande.

## Écart voulu avec le hub Rust

Le hub Rust de référence diffuse, annonce et adopte la coordonnée sans regarder son point. Ses requêtes
(`src/sql_rust.h`) restent telles quelles ; celles du hub C sont dans `src/sql_point_reference.h`,
`src/sql_adoption.h`, `src/routes_bases_w.c` et `src/poller.c`. Pour une référence qui n'est pas au
repère au sol, les relais, l'adoption et les coordonnées sont les mêmes que ceux du Rust ; seul le point
annoncé par RINEX et PPK change pour `apc_l1`.

## Essais

- `make check-point-reference` : signe et axe comparés à un calcul indépendant (latitude géodésique par
  bissection, cinq lieux), refus, contenu des 1005 et 1006, point de la moyenne PPP.
- `make essai-point-reference` : de bout en bout sur 127.0.0.1 (hub, tâches de fond, relais, RINEX et PPK
  sur observations simulées).

Les deux sont dans `make check`. Rien n'a été essayé sur un vrai récepteur.

## Limites

- Une référence au centre de phase L1 d'une antenne **réelle** annoncée en 1033 est diffusée telle quelle :
  quelques centimètres d'écart vertical. Le manuel conseille alors l'ARP.
- L'excentricité horizontale déclarée par la Station (`eccentricity_en_m`) n'est pas employée : l'ARP est
  supposé à la verticale du repère.
- Les coordonnées ECEF saisies à la main gardent le point en place ; Vigie l'affiche sous les champs.
