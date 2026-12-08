# Charge et endurance du caster, vu de l'extérieur

Essais extérieurs (mission du 05/12/2026). Le caster est construit depuis `main` et employé
comme une boîte noire sur `127.0.0.1`. Rien n'a été lu ni changé dans `src/`. Le générateur de
charge (`chargeur.c`) est écrit pour ces essais.

- Paliers (§ 2 et 3) : code du caster au commit `0036a6c` (05/12/2026).
- Endurance (§ 4 et 5) : code du caster au commit `4b24487` (06/12/2026), plus récent (modules
  WebAssembly, éteints par défaut, et retouches de NEAR entre les deux).

Ce fichier est écrit par `python3 essais/exterieurs/charge.py rapport` : le § 1 vient de
`charge.entete.md`, les tableaux des § 2 à 5 viennent des relevés de `resultats/`.

## 1. À retenir

- **Nombre maximal de rovers essayé : 10 000, avec 500 sources. Le caster les sert tous, sans
  une trame perdue, sans coupure et sans refus**, avec 16 % d'un cœur et 32 Mo de mémoire.
  Aucune limite n'a été atteinte : le plafond réel est au-delà de ce que cette machine d'essai
  peut ouvrir (20 000 fichiers ouverts par processus).
- **Délai entre la source et le rover** à 10 000 rovers : 0,55 ms pour la moitié des trames,
  0,95 ms pour 95 %, 1,4 ms pour 99 %. Il contient le temps passé dans le générateur lui-même :
  c'est une borne haute. Sur un vrai réseau, le délai du réseau s'y ajoute et le domine.
- **Mémoire** : 7,4 Mo à vide, puis environ 2,5 ko par rover (10 Mo à 1 000 rovers, 32 Mo à
  10 000).
- **Simulation d'un Raspberry Pi 4** (caster bridé à 25 % d'un cœur et 1 Gio) : mêmes résultats
  jusqu'à 10 000 rovers, sans perte. À 10 000 rovers le bridage retient parfois le caster : le
  délai de 99 % des trames reste à 1,35 ms en régime normal, avec des pointes à 65 ms (pire
  trame : 119 ms). **Ce n'est pas une mesure sur un Pi** : voir « Simulation » plus bas.
- **Endurance à 1 000 rovers**, connexions et déconnexions en continu : **13 h 17 sans une
  trame perdue, sans coupure ni refus**, caster normal comme caster bridé (§ 4 et 5, tableau
  heure par heure). La mémoire reste plate (environ 10 Mo) : pas de fuite visible.
- **Les 24 h prévues n'ont pas pu être faites.** La machine d'essai est une machine louée dans
  le nuage : elle a redémarré quatre fois et chaque redémarrage arrête l'essai. Les quatre
  essais arrêtés (1 h 47, 2 h 45, 53 min, puis 13 h 17) n'ont **jamais** perdu une trame. Les
  trois premiers sont gardés dans `resultats/interrompu-*` (non versés dans Git) ; le dernier,
  le plus long, est celui des tableaux. Pour avoir 24 h, il faut une machine qui ne redémarre
  pas (par exemple le Pi d'essai, avec l'accord du propriétaire).

### Ce qui est simulé

- **Sources** : `B0001`, `B0002`… réparties sur une grille couvrant la France. Chacune envoie
  un lot de 450 octets par seconde (trois trames RTCM de remplissage au CRC juste, plus une
  trame d'horodatage de type 4095).
- **Rovers** : 80 % sur un point de montage fixe (répartis également entre les sources), 20 %
  sur `NEAR` avec une GGA toutes les 10 s ; 70 % en NTRIP 1, 30 % en NTRIP 2. En clair, sans
  compte (réglages par défaut du caster).
- **Mesures** : chaque rover vérifie le CRC de toutes les trames, lit l'heure d'envoi dans la
  trame d'horodatage (délai), et suit le numéro d'ordre de sa source (un numéro manquant est
  une trame perdue ; un numéro répété ou qui recule est compté « en désordre »). Une trame au
  CRC faux compte une fois, quel que soit le nombre d'octets sautés pour la retrouver. Une
  source dont le lot précédent n'est pas encore parti (le caster ne la lit plus) saute le lot :
  il est compté « non envoyé », et les rovers voient le trou comme une perte. Le processeur et
  la mémoire du caster sont lus dans `/proc`.
- **Délais des tableaux** : chaque relevé (5 s pour les paliers, 1 min pour l'endurance) donne
  ses centiles ; le tableau en montre la médiane, et la colonne « Pire 99 % » le plus mauvais
  relevé. Le « 99 % » n'est donc pas le 99 % exact sur toute la durée.
- **Endurance** : chaque rover reste connecté un temps tiré au hasard (120 s en moyenne), part,
  puis revient dans les 2 s : environ 8 arrivées et 8 départs par seconde, 700 000 connexions en
  24 h.

### Simulation d'un Raspberry Pi 4 : ce qu'elle vaut

- Le caster n'emploie qu'un fil d'exécution (vu dans `/proc`). Il est placé dans un groupe de
  contrôle (cgroup) limité à **25 % d'un cœur** de la machine d'essai (Xeon à 2,1 GHz pour les
  paliers, à 2,3 GHz pour l'endurance) et à **1 Gio** de mémoire. Hypothèse retenue : un cœur de Pi 4 (Cortex-A72 à 1,5 GHz) vaut à peu
  près un quart d'un cœur de ce Xeon pour ce genre de travail. **Cette proportion est une
  estimation, pas une mesure.**
- Ce que la simulation ne reproduit pas : le processeur ARM lui-même (caches, chiffrement sans
  instructions AES), la carte SD, le réseau du Pi, la chauffe. Le générateur de charge, lui,
  n'est pas bridé.
- Le bridage se fait par périodes de 10 ms : quand le caster a consommé sa part, il est mis en
  pause jusqu'à la période suivante. Un vrai Pi ne fait pas ces pauses ; les pointes de délai
  du tableau bridé viennent d'elles.
- Seule une mesure sur le Pi lui-même (machine le serveur d'essai) tranchera ; elle demande l'accord du
  propriétaire et n'a pas été faite.

### Limites de la méthode

- Tout est sur une seule machine : le générateur et le caster se partagent 4 cœurs ; pas de
  vrai réseau (ni pertes, ni latence, ni débit limité).
- TLS n'est pas dans ces paliers (le générateur ne parle qu'en clair) ; le coût de TLS par
  rover reste à mesurer.
- Rovers sans compte : avec `rover_auth_file`, chaque connexion coûte un calcul d'empreinte en
  plus ; non mesuré ici.
- Une perte juste avant la déconnexion d'un rover, ou juste à sa connexion (le premier numéro
  reçu sert de point de départ), ne se voit pas.
- Les paliers des § 2 et 3 et l'endurance datent d'avant la mesure des lots non envoyés et du
  désordre (marqués « — » ou « non mesurés ») ; les prochains relevés les auront.
- Pendant l'endurance des tableaux (07 et 08/12), rien d'autre ne tournait sur la machine que les
  deux casters et leurs générateurs.

## 2. Paliers, caster non bridé

Relevé du 05/12/2026, commit `0036a6c`, machine : Intel(R) Xeon(R) Processor @ 2.10GHz, 4 cœurs, 16087 Mio. Chaque palier : montée, 10 s d'attente, puis 120 s de mesure.

| Rovers | Sources | Rovers servis | Délai 50 % | 95 % | 99 % | Pire 99 % sur 5 s | Pire délai | Trames perdues | CRC faux | Lots non envoyés | Coupures | Refus | Processeur du caster | Mémoire du caster |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 100 | 50 | 100 | 0,30 ms | 0,45 ms | 0,80 ms | 2,60 ms | 7,5 ms | 0 sur 12 000 | 0 | — | 0 | 0 | 0,8 % d'un cœur | 7,9 Mo |
| 1 000 | 100 | 1 000 | 0,30 ms | 0,45 ms | 0,60 ms | 1,25 ms | 7,2 ms | 0 sur 120 000 | 0 | — | 0 | 0 | 2,8 % d'un cœur | 10,1 Mo |
| 5 000 | 250 | 5 000 | 0,45 ms | 0,70 ms | 0,95 ms | 4,10 ms | 10,8 ms | 0 sur 600 000 | 0 | — | 0 | 0 | 8,6 % d'un cœur | 19,7 Mo |
| 10 000 | 500 | 10 000 | 0,55 ms | 0,95 ms | 1,40 ms | 2,35 ms | 16,6 ms | 0 sur 1 200 000 | 0 | — | 0 | 0 | 15,7 % d'un cœur | 31,8 Mo |

Trames perdues, CRC faux, coupures et refus : montée comprise. Délais : médiane des centiles de chaque relevé de 5 s du régime établi (le « 99 % » n'est donc pas le 99 % exact de toute la mesure) ; la colonne « Pire 99 % sur 5 s » donne le plus mauvais de ces relevés. « — » : non mesuré par ce relevé, plus ancien que la mesure.

## 3. Paliers, caster bridé comme un Raspberry Pi 4 (simulation)

Bridage : processeur : 25 % d'un cœur ; mémoire : 1024 Mio. Relevé du 05/12/2026.

| Rovers | Sources | Rovers servis | Délai 50 % | 95 % | 99 % | Pire 99 % sur 5 s | Pire délai | Trames perdues | CRC faux | Lots non envoyés | Coupures | Refus | Processeur du caster | Mémoire du caster |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 100 | 50 | 100 | 0,35 ms | 0,45 ms | 1,05 ms | 3,50 ms | 10,2 ms | 0 sur 12 000 | 0 | — | 0 | 0 | 0,8 % d'un cœur | 7,9 Mo |
| 1 000 | 100 | 1 000 | 0,30 ms | 0,45 ms | 0,75 ms | 2,25 ms | 12,3 ms | 0 sur 120 000 | 0 | — | 0 | 0 | 2,8 % d'un cœur | 10,2 Mo |
| 5 000 | 250 | 5 000 | 0,40 ms | 0,70 ms | 1,00 ms | 2,30 ms | 24,9 ms | 0 sur 600 000 | 0 | — | 0 | 0 | 8,6 % d'un cœur | 19,6 Mo |
| 10 000 | 500 | 10 000 | 0,55 ms | 0,95 ms | 1,35 ms | 64,60 ms | 118,5 ms | 0 sur 1 200 000 | 0 | — | 0 | 0 | 15,5 % d'un cœur | 32,6 Mo |

Trames perdues, CRC faux, coupures et refus : montée comprise. Délais : médiane des centiles de chaque relevé de 5 s du régime établi (le « 99 % » n'est donc pas le 99 % exact de toute la mesure) ; la colonne « Pire 99 % sur 5 s » donne le plus mauvais de ces relevés. « — » : non mesuré par ce relevé, plus ancien que la mesure.

Le bridage a retenu le caster pendant 0 période(s) de 10 ms sur 2 062 à 100 rovers ; 2 période(s) de 10 ms sur 7 062 à 1 000 rovers ; 14 période(s) de 10 ms sur 14 534 à 5 000 rovers ; 204 période(s) de 10 ms sur 16 859 à 10 000 rovers.

## 4. Endurance à 1 000 rovers (24 h prévues), caster non bridé

Départ : 07/12/2026 11:46:55 (UTC). 1 000 rovers, 100 sources, session moyenne de 120 s (un rover part, un autre arrive, sans arrêt). Caster non bridé. Relevé toutes les minutes ; une ligne par heure ci-dessous.

**Essai arrêté au bout de 13,3 h sur les 24 prévues** : la machine d'essai a redémarré pendant l'essai le 08/12/2026 à 01:04 UTC, une minute après le dernier relevé (voir le § 1). Les chiffres ci-dessous couvrent toute la durée faite.

| Heure | Rovers ouverts | Connexions depuis le départ | Mémoire du caster | Processeur | Délai 50 % | 95 % | 99 % | Pire 99 % sur 1 min | Trames perdues | Coupures | Refus | CRC faux |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 997 | 31 018 | 9,84 Mo | 2,3 % | 0,20 ms | 0,35 ms | 0,55 ms | 1,15 ms | 0 | 0 | 0 | 0 |
| 2 | 995 | 60 945 | 9,84 Mo | 2,4 % | 0,20 ms | 0,35 ms | 0,55 ms | 0,90 ms | 0 | 0 | 0 | 0 |
| 3 | 994 | 90 745 | 9,88 Mo | 2,2 % | 0,20 ms | 0,35 ms | 0,45 ms | 0,70 ms | 0 | 0 | 0 | 0 |
| 4 | 987 | 120 484 | 9,89 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,75 ms | 0 | 0 | 0 | 0 |
| 5 | 993 | 150 330 | 9,89 Mo | 2,2 % | 0,20 ms | 0,35 ms | 0,50 ms | 0,95 ms | 0 | 0 | 0 | 0 |
| 6 | 993 | 179 957 | 9,89 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,50 ms | 0,70 ms | 0 | 0 | 0 | 0 |
| 7 | 992 | 209 759 | 9,89 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,55 ms | 0 | 0 | 0 | 0 |
| 8 | 996 | 239 676 | 9,89 Mo | 1,9 % | 0,15 ms | 0,30 ms | 0,45 ms | 0,80 ms | 0 | 0 | 0 | 0 |
| 9 | 995 | 269 515 | 9,91 Mo | 2,2 % | 0,20 ms | 0,35 ms | 0,50 ms | 0,80 ms | 0 | 0 | 0 | 0 |
| 10 | 990 | 299 218 | 9,91 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,55 ms | 0 | 0 | 0 | 0 |
| 11 | 991 | 329 003 | 9,91 Mo | 2,0 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,55 ms | 0 | 0 | 0 | 0 |
| 12 | 993 | 358 712 | 9,91 Mo | 1,9 % | 0,15 ms | 0,30 ms | 0,40 ms | 0,55 ms | 0 | 0 | 0 | 0 |
| 13 | 988 | 388 471 | 9,91 Mo | 2,0 % | 0,15 ms | 0,30 ms | 0,40 ms | 0,50 ms | 0 | 0 | 0 | 0 |
| 14 | 990 | 397 089 | 9,91 Mo | 1,7 % | 0,15 ms | 0,25 ms | 0,40 ms | 0,45 ms | 0 | 0 | 0 | 0 |

Bilan : 13,3 h, 397 089 connexions de rovers ; mémoire 9,76 Mo à la première minute, 9,84 Mo après 1 h, 9,91 Mo à la fin, maximum 9,91 Mo ; pente après la première heure : 4,6 ko par heure ; 0 trame perdue, 0 coupure, 0 refus, 0 CRC faux (lots non envoyés et désordre : non mesurés par ce relevé, plus ancien que la mesure).

## 5. Endurance à 1 000 rovers (24 h prévues), caster bridé (simulation)

Départ : 07/12/2026 11:46:56 (UTC). 1 000 rovers, 100 sources, session moyenne de 120 s (un rover part, un autre arrive, sans arrêt). Caster bridé (processeur : 25 % d'un cœur ; mémoire : 1024 Mio) : simulation. Relevé toutes les minutes ; une ligne par heure ci-dessous.

**Essai arrêté au bout de 13,3 h sur les 24 prévues** : la machine d'essai a redémarré pendant l'essai le 08/12/2026 à 01:04 UTC, une minute après le dernier relevé (voir le § 1). Les chiffres ci-dessous couvrent toute la durée faite.

| Heure | Rovers ouverts | Connexions depuis le départ | Mémoire du caster | Processeur | Délai 50 % | 95 % | 99 % | Pire 99 % sur 1 min | Trames perdues | Coupures | Refus | CRC faux |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 989 | 30 834 | 9,92 Mo | 2,3 % | 0,20 ms | 0,35 ms | 0,55 ms | 0,95 ms | 0 | 0 | 0 | 0 |
| 2 | 988 | 60 647 | 10,05 Mo | 2,4 % | 0,20 ms | 0,35 ms | 0,55 ms | 1,15 ms | 0 | 0 | 0 | 0 |
| 3 | 988 | 90 686 | 10,08 Mo | 2,3 % | 0,20 ms | 0,35 ms | 0,50 ms | 0,75 ms | 0 | 0 | 0 | 0 |
| 4 | 992 | 120 313 | 10,08 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,65 ms | 0 | 0 | 0 | 0 |
| 5 | 991 | 150 274 | 10,08 Mo | 2,2 % | 0,20 ms | 0,35 ms | 0,50 ms | 0,70 ms | 0 | 0 | 0 | 0 |
| 6 | 995 | 179 612 | 10,08 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,50 ms | 0,85 ms | 0 | 0 | 0 | 0 |
| 7 | 994 | 209 472 | 10,08 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,55 ms | 0 | 0 | 0 | 0 |
| 8 | 991 | 239 513 | 10,08 Mo | 1,9 % | 0,15 ms | 0,30 ms | 0,45 ms | 0,65 ms | 0 | 0 | 0 | 0 |
| 9 | 991 | 269 369 | 10,08 Mo | 2,2 % | 0,20 ms | 0,35 ms | 0,50 ms | 0,70 ms | 0 | 0 | 0 | 0 |
| 10 | 990 | 299 191 | 10,08 Mo | 2,1 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,55 ms | 0 | 0 | 0 | 0 |
| 11 | 992 | 328 793 | 10,08 Mo | 2,0 % | 0,20 ms | 0,30 ms | 0,45 ms | 0,65 ms | 0 | 0 | 0 | 0 |
| 12 | 992 | 358 407 | 10,08 Mo | 1,9 % | 0,15 ms | 0,30 ms | 0,40 ms | 0,55 ms | 0 | 0 | 0 | 0 |
| 13 | 991 | 388 262 | 10,32 Mo | 1,9 % | 0,15 ms | 0,30 ms | 0,40 ms | 12,85 ms | 0 | 0 | 0 | 0 |
| 14 | 993 | 396 870 | 10,32 Mo | 1,7 % | 0,15 ms | 0,30 ms | 0,40 ms | 0,45 ms | 0 | 0 | 0 | 0 |

Bilan : 13,3 h, 396 870 connexions de rovers ; mémoire 9,86 Mo à la première minute, 9,92 Mo après 1 h, 10,32 Mo à la fin, maximum 10,32 Mo ; pente après la première heure : 9,3 ko par heure ; 0 trame perdue, 0 coupure, 0 refus, 0 CRC faux (lots non envoyés et désordre : non mesurés par ce relevé, plus ancien que la mesure).
