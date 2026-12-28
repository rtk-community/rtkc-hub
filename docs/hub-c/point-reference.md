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

La hauteur est jugée sûre si elle est renseignée, comprise entre 0 et 100 m (bornes de
`PATCH /bases/{mp}`), et si la Station n'en déclare pas une autre dans ses métadonnées (plus de 1 cm
d'écart : on ne sait pas laquelle est juste). La hauteur de la Station ne remplace jamais celle du hub.
Une hauteur de 0 est une déclaration valable : antenne posée sur le repère.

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
  coupure. L'alerte d'un relais supprimé ou désactivé est close (15 s environ).
- **Contenu de la 1006.** Quand la source émet une 1006 et que la référence vient du repère au sol, la
  hauteur du message est remplacée par celle qui a servi au calcul : position moins hauteur redonne le
  repère. Une 1006 porte au plus 6,5535 m ; au-delà, le relais émet une 1005, jamais une hauteur
  tronquée. Pour une référence à l'ARP ou au centre de phase, la hauteur de la source est gardée.
- **Adoption de la moyenne PPP.** La moyenne garde le point de la référence en place. Elle est refusée
  (409, rien de changé) si l'une est au repère au sol et l'autre non, ou si rien ne dit que la moyenne
  y est ramenée (antenne sans modèle ANTEX, hauteur manquante). Le contrôle de la diffusion compare la
  1005 lue à l'ARP attendu.
- **Moyenne PPP calculée avec d'autres réglages.** Le service PPP note, avec chaque moyenne, le repère, le
  point, la hauteur et l'antenne qui ont servi (table `base_ppp_mean_settings`). S'ils diffèrent de ceux de la
  base, ou ne sont pas notés, l'adoption est refusée (409) et la correction automatique ne touche à rien,
  même quand le service PPP est arrêté ou n'est pas encore repassé. Un changement sans effet sur le calcul
  (la hauteur d'une référence à l'ARP) ne bloque rien.
- **Adoption d'un levé absolu.** Refusée (409) si l'antenne de la base n'est plus celle du levé, ou, pour le
  point « repère au sol », si la hauteur a changé depuis : le levé a été ramené au sol avec l'ancienne.
  Adopter l'ARP du même levé reste possible. La qualité du levé est jugée à part :
  [`adoption-leve.md`](adoption-leve.md).
  Si la base est en train d'être modifiée, l'adoption attend, puis contrôle les réglages à jour.
- **Alignement sur le réseau** (`POST /network/adopt`). La solution du réseau ne dit pas si elle est au
  repère ou à l'antenne : une base au repère au sol est écartée et nommée dans `refused` ; si toutes celles
  de la demande le sont, la réponse est 409 et rien ne change. Même réponse si l'écart montré avant
  l'accord (`expected_de`, `expected_dn`, `expected_du`, une seule base) a changé de plus de 5 mm.
- **Changer seulement le point.** Passer `ref_point` de `marker` à `arp`, `apc_l1` ou vide sans donner
  `ref_x`, `ref_y`, `ref_z` (ni `reset_reference`) est refusé (400) : le repère au sol serait diffusé comme
  antenne. Adopter l'ARP d'un levé change les deux ensemble.
- **Écart suggéré à la Station** (`GET /station/position-check`). La 1005 est comparée à la référence
  ramenée à l'ARP ; sans hauteur sûre, le hub ne suggère rien à partir de sa référence.
- **Génération de référence.** Le point `marker` et la hauteur qui va avec déplacent la position diffusée :
  les changer ouvre une nouvelle `reference_generation` et émet `reference_changed`. Une demande qui change
  à la fois le point, la hauteur et les coordonnées peut en ouvrir plusieurs.
- **Correction automatique de la surveillance.** Même refus. Les solutions RTK et réseau ne disent pas
  leur point : elles ne corrigent pas une référence au repère au sol. Le verdict et l'alerte restent.
- **RINEX.** Coordonnées ramenées à l'ARP ; sans hauteur sûre, aucune coordonnée (zéros dans
  l'en-tête, `null` dans le reçu) et la raison dans `reference.note`. `reference.point` dit le vrai
  point : `ARP`, `apc_l1` ou `marker`.
- **PPK.** Base à l'ARP ; sans hauteur sûre, le calcul est refusé (`failed`, avec la raison).
- **Position lue dans le flux.** `reset_reference`, la première 1005 d'une base sans référence, et celle
  qui suit un changement de référence déclaré par la Station donnent une position d'antenne : un point `marker` resté de l'ancienne référence est effacé, sauf si
  `ref_point` est donné dans la même demande.

## Écart voulu avec le hub Rust

Le hub Rust de référence diffuse, annonce et adopte la coordonnée sans regarder son point. Ses requêtes
(`src/sql_rust.h`) restent telles quelles ; celles du hub C sont dans `src/sql_point_reference.h`,
`src/sql_adoption.h`, `src/routes_bases_w.c` et `src/poller.c`, et les déclencheurs dans la migration
`0191_point_reference.sql`. Celle-ci crée la table `base_ppp_mean_settings` et la fonction
`ppp_mean_settings`, qui rend les réglages d'une base dont dépend sa moyenne. Elle efface aussi le point `marker` des références déjà prises dans une 1005
(`ref_source` = `rtcm1005`). Pour une référence qui n'est pas au
repère au sol, les relais, l'adoption et les coordonnées sont les mêmes que ceux du Rust ; seul le point
annoncé par RINEX et PPK change pour `apc_l1`.

## Essais

- `make check-point-reference` : signe et axe comparés à un calcul indépendant (latitude géodésique par
  bissection, cinq lieux), refus, contenu des 1005 et 1006, point de la moyenne PPP.
- `make essai-point-reference` : de bout en bout sur 127.0.0.1 (hub, tâches de fond, relais, RINEX et PPK
  sur observations simulées), un cas par chemin ci-dessus.

Les deux sont dans `make check`. Rien n'a été essayé sur un vrai récepteur.

## Limites

- Les solutions RTK et réseau ne disent pas avec quels réglages elles ont été calculées. La correction
  automatique et l'alignement sur le réseau ne le vérifient donc pas ; la moyenne RTK de l'ancien réglage est
  effacée par le service au tour suivant (15 s), s'il tourne.
- Après la mise à jour qui apporte la migration 0191, la moyenne PPP d'une base n'est adoptable qu'à partir de
  la première solution écrite par le nouveau service PPP.
- Une référence au centre de phase L1 d'une antenne **réelle** annoncée en 1033 est diffusée telle quelle :
  quelques centimètres d'écart vertical. Le manuel conseille alors l'ARP.
- **Moyenne PPP entre ARP et centre de phase.** Une moyenne au centre de phase (antenne absente de l'ANTEX,
  ou aucun fichier ANTEX) reste adoptable comme ARP, et une moyenne à l'ARP comme centre de phase L1.
  L'erreur verticale est l'écart entre ces deux points : quelques centimètres, plus de 10 cm pour certaines
  grandes antennes géodésiques. Le point de la moyenne est dit dans l'état PPP de la base ; charger un
  fichier ANTEX qui contient l'antenne évite cet écart.
- Le contrôle qualité du flux (écart de la 1005, score, alerte `qc:position`) compare encore la 1005 à la
  référence enregistrée : pour une référence au repère au sol, il montre la hauteur d'antenne comme un
  écart.
- L'excentricité horizontale déclarée par la Station (`eccentricity_en_m`) n'est pas employée : l'ARP est
  supposé à la verticale du repère.
- Les coordonnées ECEF saisies à la main gardent le point en place ; Vigie l'affiche sous les champs, et dit
  quand il est déduit de l'antenne annoncée. Vigie n'a pas de réglage du point : il change par l'adoption
  d'un levé ou par `PATCH /bases/{mp}`.
