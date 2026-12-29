# MRTKLIB

Projet de H. Shiono et contributeurs, <https://github.com/h-shiono/MRTKLIB>. Langage : C11.
Version : voir [`ORIGINE`](ORIGINE). Licence : [`LICENCE.md`](LICENCE.md).

**À quoi il sert.** Deux usages, une seule version :

- outil d'essai, compilé seul ici (`mrtk post`, `mrtk convert`) et comparé à RTKLIB-EX ;
- bibliothèque liée dans `vbsd`, le moteur du VBS, par sa propre recette
  (`deploy/vbsd/Dockerfile`). `tiers/tiers.sh verifier` refuse deux commits différents : les
  deux changent dans la même PR.

Le hub ne l'appelle pas et n'y est pas lié. Sa liste des moteurs n'en porte que le nom et la version
prévue (`c/rtkc-hub/src/moteurs.c`), jamais montrés dans Vigie.

**L'employer.** Il faut `git`, `cc`, `cmake` et, depuis la v0.7.21, zlib (`zlib1g-dev`).

```bash
tiers/tiers.sh compiler mrtklib     # télécharge, vérifie, compile dans tiers/build/mrtklib
tiers/tiers.sh jeux mrtklib         # les 6 jeux d'essai (données publiques de RTKLIB-EX)
```

**L'enlever.** Effacer `tiers/sources/mrtklib` et `tiers/build/mrtklib` (hors du dépôt).
