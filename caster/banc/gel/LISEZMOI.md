# Banc figé : transcriptions de ce caster

Ce dossier garde ce que **ce caster** répond aux scénarios du banc (`banc/scenarios/`) :
réponses, flux, fermetures, lignes de journal, après la normalisation de `banc/normalisation.txt`
et les règles de `regles.txt`. C'est la référence de `make banc-attendus`, jouée en CI
(décision D4 du propriétaire, 09/12/2026 : figer les enregistrements de ce caster).

- `NN-nom.txt` : une transcription par scénario, produite par `build/caster` (binaire durci du
  dépôt), jamais écrite ni retouchée à la main.
- `regles.txt` : règles appliquées des deux côtés, à l'enregistrement comme à la comparaison.
  Elles ne cachent aucune différence de comportement ; chacune dit où la valeur qu'elle
  remplace est vérifiée.

## À quoi il sert

`make banc-attendus` rejoue les scénarios de `BANC_ATTENDUS` (Makefile) avec `build/caster` et
compare chaque transcription à celle d'ici : **tout écart fait échouer**, et un scénario sans
transcription figée aussi (il n'est jamais sauté). C'est un essai de non-régression du
comportement observable du caster, sans aucun autre binaire.

`make banc-reference` (aussi en CI) compare en plus ce caster aux transcriptions enregistrées de
la référence (`banc/oracle/`), avec les écarts voulus de `banc/ecarts-voulus.txt` : la preuve
de compatibilité demandée par `AGENTS.md` § 3 ne change pas.

## Quand le refaire

Quand un changement **voulu** du caster modifie ce que le banc observe, ou quand un scénario,
`banc/config/`, `banc/banc.py`, `banc/normalisation.txt` ou `regles.txt` change :

```sh
make banc-gel
```

Il enregistre deux fois de suite ; il ne remplace rien si les deux enregistrements diffèrent, s'il
manque un scénario, ou si le caster n'a pas démarré dans l'un d'eux. Le gel refait est commité
**dans la même PR** que le changement, et son diff y est relu : c'est lui qui montre ce qui a
changé dans le comportement. Refaire le gel pour faire passer un écart non compris est interdit
(`AGENTS.md` § 3) : un écart non voulu est une régression à corriger.

Enregistré le 09/12/2026 (mission 43), deux enregistrements identiques.
