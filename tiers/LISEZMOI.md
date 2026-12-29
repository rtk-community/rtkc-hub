# Bibliothèques GNSS d'autres projets : RTKLIB-EX et MRTKLIB

On s'appuie sur ces deux bibliothèques, et on le dit : on les lit, on les compile, elles servent
d'oracle à nos essais et de source quand on adapte une de leurs fonctions. Mais **leurs sources ne
sont pas dans le dépôt** (AGENTS.md § 4 quater : jamais les sources complètes d'un autre projet ;
réponse du 15/12/2026, passation § 14.1). Le dépôt garde seulement nos fichiers :

| Fichier | Rôle |
|---|---|
| `versions/NOM.ORIGINE` | dépôt d'origine, étiquette et commit épinglés, nombre de fichiers |
| `versions/NOM.MANIFESTE.sha256` | empreinte SHA-256 de chaque fichier gardé de la source, licence comprise |
| `tiers.sh` | téléchargement vérifié, compilation, jeux d'essai, bac à sable |
| `comparer.py` | rapport des différences entre deux versions |
| `rapports/` | rapports du bac à sable qui ont servi à adopter une version |

| NOM | Projet | Version | Licence | Langage |
|---|---|---|---|---|
| `rtklib-ex` | RTKLIB-EX (demo5), Tim Everett et T. Takasu, <https://github.com/rtklibexplorer/RTKLIB> | `versions/rtklib-ex.ORIGINE` | BSD-2-Clause (`license.txt` de la source) | C99 |
| `mrtklib` | MRTKLIB, H. Shiono et contributeurs, <https://github.com/h-shiono/MRTKLIB> | `versions/mrtklib.ORIGINE` (le commit que compile `vbsd`) | BSD-2-Clause (`LICENSE` de la source) | C11 |

## Règles

1. **Téléchargement vérifié.** `tiers/tiers.sh recuperer NOM` récupère l'étiquette épinglée, vérifie
   qu'elle pointe sur le commit épinglé, puis que chaque fichier gardé a l'empreinte du manifeste,
   qu'il n'y en a aucun de plus et que la licence est là. Au moindre écart, rien n'est posé. Les
   sources vont dans `tiers/sources/NOM`, **hors dépôt** (`.gitignore`) ; `compiler`, `jeux` et
   `essayer` les téléchargent d'eux-mêmes s'il le faut.
2. **On ne modifie jamais ces sources.** `tiers/tiers.sh verifier` refuse une source téléchargée
   changée, et tout fichier versionné sous `tiers/` qui n'est pas à nous (la CI le lance, flux
   `tiers.yml`, sans réseau).
3. **Une adaptation va dans notre code**, réécrite en C23 (`-std=c23 -Wall -Wextra -Wpedantic
   -Werror`, gcc-14 et clang-18). Elle le dit en tête de fonction, avec la mention de copyright
   d'origine : « adapté de RTKLIB-EX 2.5.1, `src/rtcm2.c`, `decode_word` ». Elle est inscrite à
   `THIRD_PARTY.md`, comme emprunt provisoire à remplacer.
4. **Ces bibliothèques ne sont jamais liées à nos programmes.** On les compile à part, dans leur
   propre langage (C99 pour RTKLIB-EX, C11 pour MRTKLIB), pour les essais seulement.
5. **Salle blanche du caster** : le code de flux et de caster NTRIP (`stream.c`, `streamsvr.c`,
   `str2str` ; `mrtk_stream.c`, `mrtk_streamsvr.c`, `apps/str2str`) n'est jamais lu pour le caster.
6. MRTKLIB reste épinglée au **même commit** que celui que compile `vbsd`
   (`deploy/vbsd/Dockerfile`) : `verifier` refuse sinon. Les deux changent dans la même PR.
7. **zlib.** MRTKLIB la demande depuis la v0.7.21 (lecture des `.gz`) ; le Makefile de `vbsd` ne la lie pas.
   `-lz` est ajouté dans **notre** recette (`deploy/vbsd/Dockerfile`, variable `MRTKLIB_LIB` de `make`), jamais
   dans le code de l'auteur. Noté aussi dans `versions/mrtklib.ORIGINE` (clé `demande`).

Ce qui est gardé de chaque source (et donc vérifié) : sources, en-têtes, programmes en ligne de
commande, fichiers de construction, licences, et pour RTKLIB-EX ses données d'essai publiques
(`test/data/rinex`, `test/data/rcvraw`). Pas les binaires (DLL, `.so`, `.exe`), ni les interfaces
graphiques, ni les grosses données d'essai de MRTKLIB. La liste exacte est la fonction `selection`
de `tiers.sh`.

## Commandes

```bash
tiers/tiers.sh verifier                  # sans réseau : versions, manifestes, MRTKLIB au commit de vbsd
tiers/tiers.sh recuperer rtklib-ex       # télécharge et vérifie la version épinglée (tiers/sources/)
tiers/tiers.sh compiler rtklib-ex        # programmes dans tiers/build/rtklib-ex (rnx2rtkp, convbin)
tiers/tiers.sh compiler mrtklib          # programme dans tiers/build/mrtklib (mrtk)
tiers/tiers.sh jeux rtklib-ex            # les 6 jeux d'essai avec la version épinglée
```

`tiers/sources/` et `tiers/build/` ne sont pas versionnés. Il faut `git`, `cc`, `cmake`, `python3`, et
pour MRTKLIB les en-têtes de zlib (`zlib1g-dev`) ; rien d'autre n'est installé.

## Mettre à jour : le bac à sable

Une nouvelle version s'essaie **avant** d'entrer, sur votre machine, sans rien changer au dépôt :

```bash
tiers/tiers.sh essayer mrtklib v0.7.21
```

1. récupère l'étiquette demandée (et rien d'autre) dans `tiers/build/bac-a-sable/` ;
2. compile l'ancienne version (l'épinglée, vérifiée) et la nouvelle, chacune à part ;
3. passe les **mêmes jeux** avec les deux, sans réseau quand `unshare -rn` est permis :
   positions en solution seule, cinématique et statique (`rnx2rtkp` / `mrtk post`), et conversions
   RTCM 3, RTCM 2 et u-blox vers RINEX (`convbin` / `mrtk convert`), sur les données publiques de
   RTKLIB-EX ;
4. écrit `rapport.md` : fichiers de sources changés, puis pour chaque jeu « identique » ou le détail
   (époques, qualité de la solution, écart 3D médian et maximal, lignes RINEX changées).

Si le rapport convient : `tiers/tiers.sh adopter mrtklib v0.7.21` (réécrit `versions/mrtklib.ORIGINE`
et le manifeste), puis une PR qui ne porte que cette mise à jour (et, pour MRTKLIB, `deploy/vbsd/Dockerfile` et `bench/mrtklib/Dockerfile`), avec le
rapport rangé dans `tiers/rapports/`. Le rapport **détecte** un changement, il ne dit pas quelle
version a raison : un changement de résultats de positionnement qui compte pour nous se mesure
selon AGENTS.md § 4 ter (protocole gelé avant la mesure).

**Limite des jeux actuels** : les données d'essai de RTKLIB-EX datent de 2005 à 2012 (GPS et
GLONASS, anciens messages RTCM, u-blox de 2008). Elles ne passent pas par le code des signaux
récents (Galileo, BeiDou, MSM, PPP-AR), où se font la plupart des changements : essayée contre
v2.5.0, RTKLIB-EX v2.5.1 donne aussi « identique », avec 52 fichiers de sources changés. « Identique »
veut donc dire « rien de cassé sur ces jeux », pas « aucun changement ». Un jeu récent et public
(IGS, données livrées avec MRTKLIB) est à ajouter ; le comparateur, lui, voit bien un écart
(`python3 -I tiers/comparer.py --essai`).

La veille hebdomadaire (`scripts/veille-outils.py`) signale chaque nouvelle version des deux.

## Rapports

| Rapport | Verdict |
|---|---|
| [`rapports/mrtklib-v0.7.19-v0.7.20.md`](rapports/mrtklib-v0.7.19-v0.7.20.md) (15/12/2026) | identique sur les 8 fichiers des 6 jeux (voir la limite des jeux plus haut) ; **adoptée le 15/12/2026** avec `vbsd` (accord du propriétaire) |
| [`rapports/mrtklib-v0.7.20-v0.7.21.md`](rapports/mrtklib-v0.7.20-v0.7.21.md) (29/12/2026) | identique sur les 8 fichiers des 6 jeux ; stations virtuelles de `vbsd` identiques au bit près sur 9 couples simulés et en RTCM ; **adoptée le 29/12/2026** avec `vbsd` ; demande zlib |
