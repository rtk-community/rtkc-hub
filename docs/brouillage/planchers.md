# Détection d'interférences et de leurres : planchers de bruit sur les jours de réglage

Première étape du protocole (`protocole.md`, § 2 et § 5). **Rien n'est réglé ni gelé ici** : ce fichier dit ce
que valent les indicateurs sur des stations saines, pour que le réglage ne pose aucun seuil sous le plancher.

Mesure : `vp_banc brouillage planchers`, détecteur seul, sans scénario, sur les journées entières de l'Alsace
du **14 novembre 2026** (jour 318, 30 stations, 708 heures-station) et du **13 janvier 2026** (jour 013, 29
stations, 696 heures-station). Ce sont les jours de réglage du protocole ; le Languedoc, réservé à l'épreuve,
n'a pas été ouvert. Calcul : 26 minutes en une tâche.

Le **plancher** d'un indicateur sur une station est la valeur qu'il ne dépasse qu'une époque sur mille (quantile
à 99,9 %). Dans chaque case : la médiane des planchers des stations de ce constructeur, puis le pire.

| Indicateur | Trimble (17 stations) | Septentrio (6 stations) | Spectra (4 stations) | Leica (2 stations) | Topcon (1 station) | Pire station | Seuil du brouillon | Seuil sous le pire plancher ? |
|---|---|---|---|---|---|---|---|---|
| chute commune du rapport signal/bruit (dB) | 0,775 ; 6,407 | 1,000 ; 1,893 | 0,901 ; 0,939 | 0,570 ; 0,731 | 1,825 ; 2,000 | 6,407 (THNV, jour 013) | 4,000 | **oui** |
| part des satellites perdus | 0,059 ; 0,111 | 0,000 ; 0,100 | 0,106 ; 0,111 | 0,062 ; 0,062 | 0,125 ; 0,125 | 0,125 (DOCO, jour 318) | 0,340 | non |
| part des satellites en saut | 0,125 ; 0,267 | 0,000 ; 0,000 | 0,118 ; 0,125 | 0,083 ; 0,111 | 0,236 ; 0,250 | 0,267 (STJ9, jour 013) | 0,250 | **oui** |
| bruit du code (m) | 0,358 ; 1,093 | 0,203 ; 0,218 | 0,003 ; 0,004 | 0,020 ; 0,021 | 0,474 ; 0,475 | 1,093 (MAKS, jour 318) | 1,000 | **oui** |
| bruit de la phase (m) | 0,004 ; 0,009 | 0,002 ; 0,002 | 0,001 ; 0,002 | 0,006 ; 0,010 | 0,004 ; 0,004 | 0,010 (ETOI, jour 318) | 0,010 | non |
| écart commun code − phase (m) | 0,224 ; 1,949 | 0,145 ; 0,337 | 0,124 ; 0,177 | 0,180 ; 0,212 | 0,202 ; 0,207 | 1,949 (EOST, jour 318) | 0,250 | **oui** |
| saut d'horloge (m) | 0,106 ; 0,122 | 0,219 ; 0,316 | 0,157 ; 0,159 | 0,154 ; 0,191 | 0,875 ; 0,904 | 0,904 (DOCO, jour 013) | 1,000 | non |
| résidu de code (m) | 1,371 ; 6,333 | 0,950 ; 1,334 | 0,807 ; 1,015 | 1,864 ; 2,648 | 1,935 ; 1,953 | 6,333 (LUCE, jour 318) | 2,000 | **oui** |
| écart de phase d'un satellite (m) | 0,093 ; 1,738 | 0,108 ; 0,113 | 0,110 ; 0,124 | 0,222 ; 0,447 | 0,112 ; 0,113 | 1,738 (NESF, jour 318) | 1,000 | **oui** |

## Ce que ce tableau dit

- **Six seuils du brouillon sur neuf sont sous le plancher d'au moins une station.** Avec eux, le détecteur
  quitte l'état sain 1 790 fois en 1 404 heures-station sur des stations saines. Le brouillon n'est donc pas un
  réglage : c'était attendu, et c'est l'objet de l'étape suivante.
- **Les stations diffèrent d'un facteur 5 à plus de 300 selon l'indicateur.** Le bruit du code va de 3 mm (Spectra, code
  lissé par le récepteur) à 1,1 m (Trimble). Un seuil unique posé au-dessus du pire plancher serait aveugle sur
  les bonnes stations ; posé plus bas, il sonnerait sans cesse sur les autres.
- **Quelques stations sortent du lot** sur un indicateur : THNV (rapport signal/bruit, 6,4 dB le 13 janvier),
  EOST (écart commun code − phase, 1,9 m), LUCE et AUBU (résidu de code, 5 à 6 m), NESF (écart de phase d'un
  satellite, 1,7 m). Je ne sais pas si c'est le site, le récepteur ou un événement réel ce jour-là.
- Les « satellites perdus » sonnent surtout sur de **vrais trous de données** (une station qui ne rend rien
  pendant un moment). Le détecteur ne peut pas distinguer une panne de transmission d'un brouillage : il dit
  « dégradé » dans les deux cas, et c'est ce qu'on attend de lui.

## Conséquence pour le réglage (à faire)

Le réglage ne peut pas être neuf nombres fixes. Piste que je vais suivre, sur le jour de réglage seulement :
chaque seuil est le plus grand de deux valeurs, un minimum commun à tous et un multiple du plancher **propre à
la station**, appris sur ses heures précédentes. Ce sont ces minimums et ces multiples qui seront gelés. Le
résidu de code devra aussi tenir compte de l'élévation du satellite.

## Premier essai des seuils appris (27/11/2026), sur le jour de réglage seulement

Le détecteur apprend maintenant le niveau propre de chaque station : chaque seuil est le plus grand d'un minimum
commun et de **trois fois** la médiane, sur deux heures, des maximums de l'indicateur par minute, appris quand
la station est saine. Les minimums sont ceux du brouillon. Rien de cela n'est gelé.

Alsace du 14 novembre, journée entière, 30 stations, sans scénario. Épisodes où le détecteur quitte l'état sain :

| Cause | Seuils fixes du brouillon | Seuils appris (multiple 3) |
|---|---:|---:|
| chute du rapport signal/bruit | 4 | 4 |
| satellites perdus | 86 | 86 |
| rafale de sauts de cycle | 31 | 29 |
| bruit | 0 | 0 |
| code contre phase | 46 | 47 |
| horloge | 12 | 2 |
| résidus | 794 | 125 |
| **total** | **973** | **293** |

- Les seuils appris divisent les fausses alarmes par trois, presque tout sur les résidus et l'horloge.
- **C'est encore très loin du critère T5** (0,1 fausse alarme par récepteur et par jour) : il en reste près de
  dix par station et par jour.
- Ce qui reste, et qui n'est pas résolu :
  - *satellites perdus* : trois stations en font l'essentiel (MIRE 45, ISLD 19, RIXH 4 longs). Ce sont de vrais
    trous de données dans leurs fichiers ; le détecteur ne peut pas les distinguer d'un brouillage ;
  - *code contre phase* : EOST (22 épisodes, jusqu'à 58 minutes) et AUBU (14). L'écart varie trop lentement pour
    qu'un niveau appris sur des maximums par minute le suive ;
  - *résidus* : ETOI et NESF (42 chacune). Pour NESF, ce sont des sauts de cycle d'un seul satellite que le
    récepteur n'annonce pas, et que l'alarme immédiate prend pour un retard ;
  - *sauts de cycle* : STJ9 (15) et DOCO (13).
- Je n'ai pas encore mesuré ce que ces seuils coûtent en détection : l'outil qui pose un scénario sur une
  station réelle reste à écrire.

## Ce que ces planchers ne disent pas

Deux jours, un seul réseau, des stations géodésiques fixes. Aucun récepteur à bas coût, aucun rover, aucun
brouillage réel.
