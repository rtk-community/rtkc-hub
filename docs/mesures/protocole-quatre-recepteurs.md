# Contrôle croisé de trois récepteurs sur une même antenne : protocole (avant toute mesure)

Règle du dépôt : `AGENTS.md`, § 4 ter. Ce fichier est commité **seul**, avant la première mesure.
Les seuils sont ensuite gelés par un commit « gel : » qui ne contient que
`docs/mesures/seuils-quatre-recepteurs.txt`. Ce qui change après le gel se dit dans les résultats,
comme un réglage, jamais comme une preuve.

## 1. But

La Station multi-récepteur du propriétaire (la station d'essai) a plusieurs récepteurs branchés sur **une
seule antenne**. Ils doivent donc voir le même ciel et donner la même position, aux bruits de
mesure près. Le but est de dire, chiffres à l'appui, si les récepteurs s'accordent, et sinon lequel
s'écarte et sur quoi (code, phase, sauts de cycle, force du signal, données manquantes).

Outil : `c_port/controle-recepteurs/` (`controle-recepteurs`), construit depuis le commit de ce
protocole, sans modification entre le réglage et l'épreuve.

## 2. Données

- Flux : **STN, STN2 et STN3** de crtk.net, en lecture seule (décision du propriétaire du
  15/12/2026). **STN4 n'est jamais lu ni branché.** Aucun autre point de montage.
- Au plus 3 connexions à la fois (une par flux), client NTRIP générique, arrêt au premier refus
  des exploitants ; source citée « Centipede-RTK ».
- Les fichiers restent **hors de tout dépôt** (par exemple `~/mesures-hors-depot/`) ; seuls les
  chiffres du résultat sont publiés dans le dépôt, avec l'empreinte SHA-256 de chaque fichier.
  Jamais de position absolue publiée : l'outil n'en écrit pas.
- Rien n'est changé sur la station d'essai lui-même pour cette mesure.

## 3. Séances

| Séance | Durée | Quand | Usage |
| --- | --- | --- | --- |
| Réglage | 1 h | jour J, heure libre | faire marcher la chaîne : enregistrement, formats, date, messages présents ; **aucun seuil n'est changé** après le gel |
| Épreuve | 24 h (00:00 à 24:00 UTC) | le premier jour UTC complet qui commence au moins 48 h après la fin du réglage | mesure, lancée **une seule fois** |

Les trois flux de chaque séance sont enregistrés en même temps. Si l'épreuve est interrompue
(coupure d'un flux de plus de 10 min, refus, panne), elle est déclarée « non concluante » avec sa
cause ; une nouvelle épreuve prend le jour UTC complet suivant, et le résultat dit qu'elle est la
deuxième.

## 4. Critères (seuils par défaut de `cr_seuils_defaut`, ceux du fichier gelé)

Calcul : masque d'élévation 15°, résidu de 0,25 cycle pour un saut entre récepteurs, époques
comparées si moins de 10 s les séparent, une position autonome toutes les 10 s, un instantané du
contrôle croisé de la Station toutes les 60 s, fenêtre du contrôle qualité d'une heure.

| Critère | Seuil | Pourquoi |
| --- | --- | --- |
| Époques communes | ≥ 600 | 10 min au moins de données communes pour conclure |
| Part des époques d'un récepteur communes à tous | ≥ 0,95 | un récepteur qui perd plus de 5 % du temps ne voit pas la même chose |
| Part des satellites vus aussi par les autres | ≥ 0,75 | seuil de satellites manquants de la Station (`ST_MISSING_RATIO`) |
| Doubles différences de code, moyenne quadratique | ≤ 1,5 m | bruit de code de récepteurs géodésiques sur une même antenne, multitrajet commun annulé |
| Doubles différences de phase (partie non entière), moyenne quadratique | ≤ 10 mm | bruit de phase de quelques millimètres ; au-delà, une voie est dégradée |
| Ligne de base estimée en code | ≤ 0,10 m | même antenne : longueur nulle attendue |
| Ligne de base estimée en phase | ≤ 5 mm | idem, à la précision de la phase |
| Sauts de cycle entre récepteurs | ≤ 1 pour mille différences | seuil du moteur (`GE_SLIPS_PER_1000_MAX`) |
| Écart moyen de C/N0 d'une bande entre deux récepteurs | ≤ 5 dB | seuil de bande affaiblie de la Station (`ST_WEAK_DB`) |
| Part des instantanés où la Station ferait un constat | ≤ 5 % | la Station ne doit presque jamais lever d'alerte sur cette installation |
| Écart des positions annoncées (1005/1006) | ≤ 0,15 m | **indicatif** : réglage de l'installateur, pas une mesure |
| Écart des positions autonomes médianes | ≤ 2 m | **indicatif** : position par le code seul |

Verdict : **conforme** si tous les critères requis passent ; **anomalie** si un critère requis
dépasse son seuil (avec le récepteur ou la paire en cause) ; **non concluant** si un critère requis
manque (« MANQUE »).

## 5. Ce qui est publié

Pour chaque paire (STN–STN2, STN–STN3, STN2–STN3) et chaque récepteur : chaque critère, sa valeur,
son seuil, passé ou non ; pour les doubles différences et le C/N0, **chaque signal séparément** et
la pire valeur, jamais une moyenne seule qui cacherait un mauvais cas. Les sauts entre récepteurs
sont listés un par un (heure, satellite, signal, cycles). Le texte et le JSON de l'outil sont
joints aux résultats, sans les fichiers de flux.

## 6. Limites connues, dites d'avance

- **Éphémérides** : sans messages d'éphémérides dans les flux (1019, 1020, 1042, 1046…), l'outil
  ne peut ni estimer la ligne de base, ni corriger l'écart d'horloge entre récepteurs : les
  critères qui en dépendent sortent « MANQUE » et le verdict est « non concluant ». La séance de réglage vérifie d'abord leur présence. S'ils manquent, la suite (les
  faire émettre par les récepteurs de la station d'essai) est une **action réelle** qui demande l'accord du
  propriétaire, et pas avant le 18/12/2026.
- Un saut d'horloge d'un récepteur (écart d'horloge entre deux récepteurs qui varie de plus de
  10 µs d'une époque à l'autre) interrompt la comparaison dans le temps de la paire concernée ; le
  nombre de sauts vus est dit dans les résultats.
- Trois récepteurs, donc trois paires : la paire en cause se reconnaît, pas toujours le récepteur
  (deux paires sur trois en anomalie montrent le récepteur commun).

## 7. Qui fait quoi

La mesure est faite par **un agent** sur le PC du propriétaire (seul à joindre crtk.net),
selon `docs/mesures/consigne-modele-terminal-quatre-recepteurs.md`. Aucun agent du cloud ne lit
ces flux.
