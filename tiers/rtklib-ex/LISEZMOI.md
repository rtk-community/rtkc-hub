# RTKLIB-EX (demo5)

Projet de Tim Everett et T. Takasu, <https://github.com/rtklibexplorer/RTKLIB>. Langage : C99.
Version : voir [`ORIGINE`](ORIGINE). Licence : [`LICENCE.md`](LICENCE.md).

**À quoi il sert.** Oracle de nos essais : calcul de position (`rnx2rtkp`) et conversion vers RINEX
(`convbin`). Ses données d'essai publiques servent aussi aux jeux d'essai de MRTKLIB. Il n'est ni
livré, ni installé sur une machine, ni lié à nos programmes. Dans le hub, la liste des moteurs n'en
porte que le nom et la version prévue (`c/rtkc-hub/src/moteurs.c`), jamais montrés dans Vigie.

**L'employer.** Rien à installer sur le système. Il faut `git` et `cc`.

```bash
tiers/tiers.sh compiler rtklib-ex   # télécharge, vérifie, compile dans tiers/build/rtklib-ex
tiers/tiers.sh jeux rtklib-ex       # les 6 jeux d'essai
```

**L'enlever.** Effacer `tiers/sources/rtklib-ex` et `tiers/build/rtklib-ex` (hors du dépôt).

**À corriger dans le dépôt du caster.** Les essais du caster avec de vrais clients prennent un autre
commit (`38875383`, dans `caster/essais/exterieurs/outils.sh`), qui n'est pas celui de l'étiquette
v2.5.1. `caster/` est une copie épinglée qu'on ne modifie pas ici.
