# Protocole, amendement E : la dérive lente en hauteur, par le mode commun

Amendement au protocole `protocole-2.md`, commité seul **avant la moindre mesure du sujet E**. Mêmes règles.

## 1. Ce qui est construit (fixé avant de l'écrire)

Un détecteur de dérive verticale lente d'une base, dans `c_port/vbs-plus/`, éteint par défaut. Idée : la
troposphère régionale est commune à toutes les bases, un vrai déplacement vertical ne touche qu'une base.

- La hauteur apparente de chaque base est estimée sur tout le réseau à la fois, avec **une seule troposphère
  régionale** (un retard zénithal et un gradient est-nord pour tout le réseau), à partir des liaisons du cœur
  réseau dont les ambiguïtés sont fixées (part non dispersive de chaque satellite) ;
- l'**écart propre à une base** (sa hauteur moins le mode commun des autres) est suivi dans le temps ; son
  bruit est estimé de façon robuste et l'écart est accumulé (CUSUM), comme au sujet D ;
- une base dont l'écart propre dépasse le seuil est signalée.

Références (à vérifier) : Wdowinski et al. 1997 (J. Geophys. Res.) ; Bar-Sever et al. 1998 (J. Geophys.
Res.) ; Tregoning et Herring 2006 (Geophys. Res. Lett.).

Ses réglages sont fixés sur l'Alsace (14 novembre) seulement, gelés par un commit noté au rapport, puis
évalués sans retouche sur l'Alsace du 18 novembre et sur le Languedoc.

## 2. Jours, réseaux et pannes

Mêmes journées qu'au sujet D : réglage sur l'Alsace du 14 novembre ; épreuve sur l'Alsace du 18 novembre et
les cinq jours du Languedoc ; jour agité (20 janvier) rapporté sans critère.

Pannes injectées à **paramètres tirés au sort par une graine** notée au rapport (type, amplitude, instant,
base), **au moins 100 pannes par type et par région**, sur des fenêtres de quatre heures, en mode « veille
seule » :

| Type | Paramètres tirés |
|---|---|
| dérive verticale lente | 2 cm/h, vers le haut ou vers le bas, début tiré dans la première heure, base tirée |
| dérive verticale plus lente | 1 cm/h, idem (rapporté sans critère) |
| saut vertical | 5 cm, instant et base tirés (rapporté sans critère) |

Fausses alertes : journées entières sans panne, huit réseaux de sept bases par région.

## 3. Critères d'acceptation

| Critère | Énoncé chiffré | Jugé sur |
|---|---|---|
| **E1** | Dérive verticale de 2 cm/h : base signalée **avant 5 cm cumulés dans 90 % des cas** | Alsace (18 novembre) et Languedoc, séparément |
| **E2** | Sans panne : **au plus 1 fausse alerte par base et par semaine** (0,14 par base et par jour) ; borne haute à 95 % donnée | Alsace (18 novembre) et Languedoc, séparément |

Le rapport dit, pour chaque région, si le détecteur passe E1 et E2. Rapporté sans critère : délai médian de
détection ; résultats à 1 cm/h et pour le saut de 5 cm ; comportement le jour agité ; comparaison à la veille
de hauteur déjà mesurée en simulation (`vp_hauteur`, non retenue).

**Précision du 23/11/2026, écrite après la mise au point sur l'Alsace du 14 novembre et avant toute mesure du
sujet E sur les jeux d'épreuve.** Réglages gelés du détecteur de hauteur : la hauteur du réseau à troposphère
commune (une pente est, une pente nord, un terme d'altitude), jugée par le détecteur adaptatif du sujet D sur
des moyennes de cinq minutes (fenêtre de 6 h arrêtée 1 h avant l'instant jugé, jugement après 3 h, cumul de
600), avec une **marge de 8 écarts-types**. Mesuré sur le jeu de mise au point : 3 fausses alertes en 43
jours-base (0,07 par base et par jour, sous le critère E2), et **aucune des dérives verticales de 2 cm/h
vue** ; avec une marge de 4, un quart sont vues, pour 35 fausses alertes. La hauteur lue ainsi varie d'elle-même
de 2,4 cm (médiane) à 7,7 cm (95 %) d'une heure à l'autre sur une base immobile. **Il est donc attendu que le
critère E1 ne soit pas tenu** ; c'est dit avant de le mesurer.

