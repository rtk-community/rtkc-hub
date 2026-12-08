# Journal de l'épreuve « interférences et leurres »

Protocole : `docs/brouillage/protocole.md`. Gel : commit `8eb203d7` du 04/12/2026, fiche `docs/brouillage/gel.md`.
Binaire de l'épreuve : empreinte SHA-256 `737826d66a97a70c…`, vérifiée par le script à chaque lancement et à chaque
reprise. L'épreuve est lancée une seule fois ; ce journal note tout ce qui l'interrompt. Un morceau fini n'est
jamais rejoué ; un morceau interrompu reprend à la ligne suivante.

Six morceaux, dans cet ordre, un seul calcul à la fois, priorité basse, dans `tmux` (session `brouillage`) :
(a) fausses alarmes du détecteur, 28 récepteurs, cinq jours entiers ; (b) niveau 1, 3 700 instances ; (c) séries
L5 avec la veille, 300 instances ; (d) niveau 2 côté rover, 1 700 instances ; (e) niveau 2 côté base, 100 passages
et leurs témoins ; (f) fausses alarmes de la veille, 40 journées-réseau, lues par tranches d'un quart d'heure.

| Date et heure (heure de Paris) | Fait |
|---|---|
| 04/12/2026, 12 h 26 | Binaire reconstruit de zéro au commit de gel : même empreinte que celui des contrôles |
| 04/12/2026, 12 h 26 | **Lancement de l'épreuve**, morceau (a). Durée attendue : 30 à 35 heures |
| 04/12/2026, 13 h 42 | Fin du morceau (a) |
| 04/12/2026, 16 h 12 | Fin du morceau (b), 3 700 instances |
| 04/12/2026, 19 h 57 | Fin du morceau (c), 300 instances |
| 05/12/2026, 02 h 26 | Fin du morceau (d), 1 700 instances |
| 05/12/2026, 06 h 39 | Fin du morceau (e), 100 passages et leurs témoins |
| 05/12/2026, 10 h 55 | **Fin du morceau (f) et de l'épreuve** : 40 journées-réseau sur 40. **Aucune interruption** du début à la fin ; le poste n'a pas redémarré ; le binaire est resté `737826d6…` |
| 05/12/2026 | Trous de données constatés à la lecture (stations sans fichier à cette heure, rien n'est rejoué) : MNTP le 30/10 à 17 h (40 instances du niveau 2 côté rover), NARB le 16/11 à 12 h (8 instances), PZNA le 27/10 à 19 h (un passage côté base et son témoin) |
| 05/12/2026 | Lecture, seule sur le poste. Un défaut de l'outil de lecture (hors Git) corrigé après l'épreuve : la borne haute des fausses alarmes débordait pour un grand compte ; même formule, calculée par logarithmes. Résultats : `docs/brouillage/resultats.md` |
| 05/12/2026, 11 h 05 | Après la lecture : `main` fusionné dans la branche (il porte la PR #46). L'épreuve n'est pas rejouée ; ses fichiers ne sont pas touchés |
| 05/12/2026, 11 h 59 | Contrôles complets du code fusionné : verts |
| 05/12/2026, 13 h 15 | **Rejeu de contrôle** (demande du propriétaire) : le morceau (a) rejoué avec le binaire fusionné (`3027cb42…`), dans un dossier à part. Les cinq fichiers sont identiques à ceux de l'épreuve, octet pour octet |
