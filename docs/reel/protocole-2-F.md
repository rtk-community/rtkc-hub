# Protocole, amendement F : le service continu de 24 heures

Amendement au protocole `protocole-2.md`, commité seul **avant la moindre mesure du sujet F**. Mêmes règles.

## 1. Ce qui est mesuré

Le service VBS+ complet (veille, cœur réseau, fabrication, sortie RTCM, journal des métriques, fichier d'état)
et ses rovers d'évaluation tournent **une journée entière sans interruption** : une seule exécution, de
00:00 à 24:00 (temps GPS), l'état du service n'étant jamais remis à zéro. Les mesures sont lues au fil de
l'eau (par quarts d'heure), pas chargées d'un bloc. Réglages gelés du protocole.

- **Languedoc**, 30 octobre 2026 (jour 303) : sept bases (AGDE, MTP2, HOLA, PARD, LACA, STMR, AIGL), **vingt
  rovers** (les trois à deux constellations et les dix-sept « GPS seul »).
- **Alsace**, 14 novembre 2026 : sept bases (DRUL, BRM2, WLBH, DBMH, BAL2, RIXH, AUBU), vingt rovers.

Machine : celle de la mission, **un seul cœur** pour l'exécution mesurée (les autres au repos).

Épreuves, chacune une exécution de 24 heures sur le Languedoc :

1. référence, sans dérangement ;
2. **coupure d'une base pendant une heure** (la base la plus proche du premier rover, de 10:00 à 11:00) ;
3. **redémarrage du service avec état perdu** : l'exécution est arrêtée à 12:00 et une nouvelle est lancée à
   12:00, sans chauffe ni état repris.

## 2. Critères d'acceptation

| Critère | Énoncé chiffré |
|---|---|
| **F1** | Mémoire : après la première heure, la mémoire résidente **ne croît pas de plus de 1 % par heure** en moyenne (pas de fuite), et son maximum est donné |
| **F2** | Temps de calcul du service par époque, vingt rovers, un cœur : **99 % des époques sous 0,5 s et aucune au-delà de 1 s** (la cadence d'une seconde est tenue) ; médiane, 99 % et maximum donnés, service seul et service avec rovers d'évaluation |
| **F3** | Flux de sortie : **aucun trou** (aucune époque manquante) pour un rover servi, hors de la coupure injectée et des fichiers de mesures manquants ; erreur d'horloge de la grille de sortie **au plus 0,5 ms** |
| **F4** | Coupure d'une base d'une heure : **aucune fausse fixation du VBS+ de plus** que dans la référence sur les mêmes heures |

Rapporté sans critère : époques fixées et fausses fixations sur 24 heures contre la somme des passages de
75 minutes des mêmes heures ; délai avant que la base revenue serve de nouveau dans un triangle ; délai
avant la première station virtuelle servie et la première fixation après le redémarrage ; nombre de bases
écartées par la veille sur 24 heures.
