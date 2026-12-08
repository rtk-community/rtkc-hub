# Modèles de base : un ou plusieurs récepteurs (6/11/2026)

L'essentiel en trois modèles. Le détail (douze usages, réseau régional SSR) est dans
[`../station/audit-multi-recepteurs.md`](../station/audit-multi-recepteurs.md).

- **Station de RTK Community** (édition normale) : **deux récepteurs au plus**.
- **Station de RTK Community Master** : **jusqu'à quatre**, avec un quatrième modèle, « site de
  référence ».

Chaque modèle se met en place dans **Réglages → Modèles multi-récepteurs**. Le second récepteur
se branche à chaud ou à froid : il est reconnu tout seul.

Dans le boîtier, pour tous les modèles :

- un **micro-ordinateur** avec Station de RTK Community : Raspberry Pi 5, Orange Pi 5 Plus ou autre carte
  ARM ou x86 sous Linux. La station seule tient sur 1 à 2 Go de mémoire : **2 à 4 Go suffisent**,
  même pour la base SSR ;
- **aucun calcul SSR dans la base** (décision du 6/11) : le SSR régional (Ginan en mode réseau),
  le PPP et le contrôle des bases tournent sur le **serveur du hub**, un VPS x86 qui sert toute la
  région ([`../deploiement-vps.md`](../deploiement-vps.md)). Une carte de 16 Go par base coûterait
  plus cher (Pi 5 16 Go à 385 $ depuis le 2/11, Orange Pi 5 Plus 16 Go vers 330 €) qu'un serveur
  partagé par toutes les bases ;
- un **SSD** (NVMe sur carte M.2, ou externe en USB) pour les journaux et les RINEX ;
- l'**alimentation USB-C** de la carte : 27 W (5,1 V, 5 A) pour un Pi 5, 5 V 4 A pour un
  Orange Pi 5 Plus ;
- avec plusieurs récepteurs, un **hub USB alimenté** (12 V), ou les ports de la carte si son
  alimentation suffit (Pi 5 : `usb_max_current_enable=1`).

Détail : [`boitier.md`](boitier.md), [`../ginan-ppp-ssr-regional.md`](../ginan-ppp-ssr-regional.md)
§5 et la plaque du boîtier dans [`plans/`](plans/).

## 1. Base expérimentale SSR (deux récepteurs)

![Base expérimentale SSR](modeles/ssr.png)

**À quoi elle sert** : alimenter Centipède sans jamais le couper, et faire en parallèle le SSR,
le PPP et le levé absolu sur le hub.

- Une antenne calibrée IGS (`TWIVSP6037L NONE`…), un séparateur passif 2 voies.
- **A** alimente Centipède en ADVNULLANTENNA (1005 au centre de phase L1). On n'y touche pas.
- **B** alimente le hub et le SSR avec l'antenne réelle (PCO et PCV appliqués par le hub), et
  enregistre le RINEX quotidien à 1 s. On peut l'essayer, le mettre à jour, le régler.
- **Centipède d'abord** : un récepteur tient des années ; ce qui coupe une base, c'est la
  maintenance (firmware, réglages, câble, redémarrage). Pendant la maintenance de A, B tient
  Centipède ; pendant les essais sur B, le SSR s'arrête et Centipède ne bouge pas. Pas de secours
  croisé. Pour faire autrement : bouton « Secours » de la chaîne.

**Récepteurs** : A **UM982** (convient au VBS Centipède, pas de P(Y)), B **mosaic-X5** (SBF,
RINEX, L5, biais de code propres pour le hub et Ginan). Ginan tourne sur le serveur du hub et lit
le flux de B sur le caster, comme celui de toute autre base.

**Pourquoi deux récepteurs** : aucun récepteur n'est bon partout. L'UM982 convient au VBS
Centipède, le mosaic-X5 donne les biais de code propres et le RINEX dont le hub et Ginan ont
besoin. Et les essais sur le récepteur SSR ne doivent jamais couper Centipède.

**Mise en place** : « Mettre en place » (A et B). Puis « Antenne » sur les deux
chaînes (type et centre de phase L1). Enfin, « Déplacer » le caster Centipède sur A et le caster
du hub sur B.

**Vérifier pour Ginan** (bouton du modèle, lecture seule) : Ginan lit sur le caster du hub le flux
de B, et ne voit que lui. Le bouton contrôle :
- qu'une sortie de B va vers le hub (nommée « hub », ou à l'adresse de la liaison hub) et qu'elle
  est en service ;
- qu'aucun filtre de types ne s'applique, ni sur la chaîne B ni sur cette sortie : MSM7 de toutes
  les constellations, éphémérides, 1005/1006 et 1033 ;
- que cette sortie présente l'antenne déclarée, pas ADVNULLANTENNA ;
- que l'antenne réelle de B est déclarée (modèle IGS) : c'est elle que porte la 1033.

Il dit quoi corriger, sans rien modifier. « Mettre en place » donne la même liste ; avant les
étapes « Antenne » et « Déplacer », elle est normalement incomplète.

## 2. Un seul récepteur

![Un seul récepteur](modeles/un.png)

**À quoi elle sert** : la base simple, de un à trois casters en temps réel (Centipède, le hub,
un autre réseau).

**Récepteur** : **UM982** conseillé. **mosaic-X5** en référence si le budget le permet.

**Mise en place** : « Ajouter un caster », pour chaque caster.

## 3. Correction en temps réel d'un ou plusieurs casters (deux récepteurs)

![Correction en temps réel](modeles/tr.png)

**À quoi elle sert** : un seul flux, plus complet et sans coupure, pour tous les casters du
récepteur A.

- A et B sont sur la même antenne (séparateur).
- B **complète** les constellations que A n'émet pas (absentes depuis 5 s), à la même époque.
- B **prend le relais** si A se tait. Le retour à A se fait après 10 s de vie continue, en fin
  d'époque.
- B garde ses propres casters et enregistrements.

**Récepteurs** : **UM982 + mosaic-X5**. Hors VBS, UM980 + mosaic-X5. Le X20P en second avis
seulement.

**Mise en place** : « Mettre en place » (A et B).

**À savoir** : les horloges des deux récepteurs diffèrent. Une constellation vient toujours tout
entière du même récepteur : les rovers en RTK classique ne voient pas la différence. Pour essayer
d'abord sans toucher les casters habituels, Master propose un point de montage expérimental.

## 4. Site de référence, jusqu'à quatre récepteurs (Master)

![Site de référence](modeles/ref.png)

| Récepteur | Rôle | Conseillé |
| --- | --- | --- |
| A | Centipède | UM982 |
| B | hub, Ginan, RINEX | mosaic-X5 |
| C | secours, second avis | UM982 ou X20P |
| D | seconde antenne à 1–5 m : un déplacement se voit au millimètre | UM982 |

**Matériel** : séparateur 1→4 (ArduSimple, seule la sortie RF1 alimente l'antenne : son récepteur
doit rester en marche), ou TW164 / TW165 (l'antenne est alimentée par n'importe quel récepteur).

**Mise en place** : avec les boutons de chaque chaîne (Secours, Compléter les constellations,
Déplacer) et un enregistrement RINEX sur B.

## Quel récepteur ?

| Récepteur | Verdict | Pourquoi |
| --- | --- | --- |
| **UM982** | conseillé pour Centipède | trois fréquences, pas de code P(Y) : convient au VBS ; ne pas mélanger UM982 et UM980 dans un groupe VBS |
| **mosaic-X5** | référence | L1/L2/L5, SBF et RINEX, portée VBS 30 à 60 km ; le meilleur pour le hub et le SSR |
| **UM980** | hors VBS | le plus complet de la famille, mais biais L2 P(Y) propre à chaque unité, non corrigé par les firmwares 20739 et 25621 |
| **X20P** | second avis | utile en comparaison ; déconseillé pour une nouvelle base ; n'émet pas ses éphémérides en RTCM (la station les complète) |
| **F9P** | RTK direct seulement | bi-fréquence : inutilisable pour le VBS |
| mosaic-G5 P6 | à vérifier | au-dessus du X5 sur le papier ; mode base et journal brut à confirmer |

Sources : `docs/base-ssr/README.md` §3.1, `docs/feuille-de-route-precision.md` §6 bis (retours
d'exploitation du réseau Centipède, relus le 3/11).

## Plans

Mât mural coulissant sur pignon ([`support-pignon.md`](support-pignon.md)), support sol, plaque
du boîtier : [`plans/`](plans/)
(`plans-supports-antenne.pdf`, DXF et SVG pour la découpe laser). Les STL des pièces à imprimer
se fabriquent avec `plans/fabriquer-plans.sh`.
