# Résultats du 19/11/2026 (réseaux simulés)

Sortie de `bench/vbs-alternative` sur un PC x86 (4 cœurs), commit `ba4957a` du dépôt pour le
cœur réseau et le rover, vbsd `0810713`, MRTKLIB v0.7.17 (`f4d5a02`), patchs #256 au commit
`f5c0ed5`, patchs `patches/vbsd-alternative` de ce chantier. Lecture et limites :
`docs/vbs/alternative-moyenne-distance.md`.

**Aucune donnée réelle** : le serveur de l'IGN n'était pas joignable depuis cette machine.

| Fichier | Contenu | Commande |
|---|---|---|
| `base.md` | 9 cas × 3 passages, dix voies : par classe, cas par cas, observations fabriquées | `banc.py --travail T --tableau --voies A,B,C,C2,C3,C4,D0,D,D25,E` |
| `base-par-distance.md` | les six voies du rapport, par groupe de distance, calme et agité séparés | `tableaux.py distance T` |
| `base-observations-fabriquees.md` | biais par satellite des observations fabriquées | `tableaux.py fabrique T` |
| `variante-antennes.md`, `variante-tri.md` | 4 cas à moyenne distance × 2 passages | `banc.py --travail T-x --variante x --cas m18,m23,m28,m33 …` puis `--tableau` |
| `variante-code-osc.md`, `variante-code-fixe.md`, `variante-phase-osc.md` | cas à 23 km × 2 passages | `banc.py --travail T-x --variante x --cas m23 …` puis `--tableau` |

Voies : A base la plus proche ; B vbsd amont ; C vbsd + patchs #256 (C2 `--dd-datum --iono-gate
0.15`, C3 `--nondisp`, C4 `--out-elmask 15`) ; Bu, Cu : recette à trois fréquences
(`--iono-sys EC`) ; D0 vbsd + correctif `0001` ; D vbsd + `0001` + `0002` (état du réseau,
masque 15°) ; D25 la même au masque de 25° ; E gnss-vrs.

Dans les tableaux, « Fausses » compte les époques fixées à plus de 5 cm en plan ou 10 cm en
hauteur ; « dont nettes », à plus du double. La dernière colonne de `base.md` est le second
rover (MRTKLIB), passage long seulement.

Les simulations sont rejouables à l'identique (mêmes arguments, mêmes fichiers) ; les temps de
première fixation et le coût dépendent de la machine.
