# Logiciels d'autres projets

Tous les programmes extérieurs que nous employons ont leur place ici : **un sous-dossier par logiciel,
jamais leurs sources** (AGENTS.md § 4 quater). Le dépôt garde seulement nos
fichiers : la version, les empreintes, la recette, la licence. On s'appuie sur ces projets, et on le dit.

## Où est quoi

| Logiciel | Sert à | Sa place | Licence |
|---|---|---|---|
| RTKLIB-EX | essais : oracle des positions et des conversions | [`rtklib-ex/`](rtklib-ex/LISEZMOI.md) | BSD-2-Clause |
| MRTKLIB | essais ; bibliothèque liée dans `vbsd` | [`mrtklib/`](mrtklib/LISEZMOI.md) | BSD-2-Clause |
| vbsd (millipede-vbs-service) | moteur du VBS, facultatif | [`vbsd/`](vbsd/LISEZMOI.md) | BSD-3-Clause ([`THIRD_PARTY.md`](../THIRD_PARTY.md)) |
| Ginan, et son pilote MongoDB | corrections SSR, facultatif | [`ginan/`](ginan/LISEZMOI.md) | Apache-2.0 ([`THIRD_PARTY.md`](../THIRD_PARTY.md)) |
| PostgreSQL, MongoDB, nginx, certbot, Open-Meteo | services, images officielles | une fiche : [PostgreSQL](fiches/postgresql.md), [MongoDB](fiches/mongodb.md), [nginx](fiches/nginx.md), [certbot](fiches/certbot.md), [Open-Meteo](fiches/open-meteo.md) | dans chaque fiche |
| Debian, Ubuntu | fond de nos images | [fiche](fiches/images-de-base.md) | selon les paquets |
| Docker, systemd, WireGuard, smartctl… | paquets du système | [fiche](fiches/systeme.md) | selon les paquets |
| age, rclone | sauvegarde chiffrée et envoyée au loin | [fiche](fiches/sauvegarde.md) | dans la fiche |
| Leaflet, ECharts, MapLibre | cartes et graphiques des pages web, servis par le hub | [`leaflet/`](leaflet/LISEZMOI.md), [`echarts/`](echarts/LISEZMOI.md), [`maplibre/`](maplibre/LISEZMOI.md) | BSD-2-Clause, Apache-2.0, BSD-3-Clause |
| SQLite | couches GeoPackage de releve, lié au rover C | [`sqlite/`](sqlite/LISEZMOI.md) | domaine public |
| Compilateurs, outils de la CI | construction et contrôles | [fiche](fiches/outils-essai.md) | non vérifié |

Les bibliothèques liées à nos programmes (OpenSSL, libevent, libpq…) viennent de Debian et ne s'appellent
pas de l'extérieur : elles n'ont ni dossier ni fiche. Le code **repris** d'un autre projet et réécrit chez
nous est inscrit dans [`THIRD_PARTY.md`](../THIRD_PARTY.md), pas ici.

## Un dossier : toujours les mêmes fichiers

| Fichier | Rôle |
|---|---|
| `ORIGINE` | nom, genre, dépôt officiel, étiquette, commit complet, licence, place et mémoire demandées, machines. **Le seul endroit où la version s'écrit** ; `aussi=` cite les fichiers du dépôt qui doivent porter la même |
| `MANIFESTE.sha256` | empreinte SHA-256 de chaque fichier gardé de la source, licence comprise |
| `recette.sh` (ou `Dockerfile`) | quels fichiers garder, comment compiler |
| `lanceur.sh` | notre seul point d'appel, pour un moteur ou un service |
| `LISEZMOI.md` | à quoi il sert, comment l'employer, comment l'enlever |
| `LICENCE.md` | nom de la licence, adresse et empreinte du texte officiel, avis à garder |

**Une bibliothèque** (`genre=bibliotheque`) est employée par nos programmes ou nos pages. Elle vient d'une
archive officielle : `ORIGINE` porte, au lieu du commit, des lignes `archive=NOM SHA256 ADRESSE`, et
`pose=` dit où la mettre (sinon `sources/NOM`). [`bibliotheques.sh`](bibliotheques.sh) la prépare, sans
git, avec un cache (`tiers/cache/`, hors dépôt) : `make`, `cargo`, les Dockerfile et la CI l'appellent.

Un outil qui ne sert qu'aux essais (`genre=essai`) n'a pas de lanceur : RTKLIB-EX et MRTKLIB. Les essais
d'un lanceur vont dans `NOM/essais/`. Un moteur ou un service peut avoir d'autres fichiers à nous
(installation, réglages) : `ORIGINE` les cite un par un (`nos_fichiers=`), sinon `verifier` les refuse.

Pour `vbsd` et Ginan, le `Dockerfile` récupère la source entière à un commit épinglé, que git vérifie :
leur manifeste ne garde que la licence, plutôt que des milliers d'empreintes qui ne diraient rien de plus.
`vbsd` n'a pas d'étiquette chez son auteur (`etiquette=aucune`) : il est pris au commit. Leurs chemins
d'avant le rangement gardent un relais (`deploy/vbsd/installer.sh`, pour la mise à jour des hubs installés)
et un renvoi (`deploy/ginan/README.md`, cité par Vigie).

À côté : `tiers.sh` (téléchargement vérifié, compilation, jeux d'essai, bac à sable), `comparer.py`
(différences entre deux versions), `fiches/` (ce qui ne se range pas ici) et `rapports/` (bacs à sable qui
ont servi à adopter une version).

**Ajouter un logiciel** : créer son dossier avec ces fichiers et l'inscrire dans `THIRD_PARTY.md`.
`tiers.sh` lit la liste des dossiers, il n'y a rien à y changer. Une fiche dit sa version ainsi :
« - Version : `valeur`, écrite dans `fichier` » ; `verifier` refuse une fiche périmée.

## Règles

1. **Téléchargement vérifié.** `tiers/tiers.sh recuperer NOM` récupère l'étiquette épinglée, vérifie
   qu'elle pointe sur le commit épinglé, puis que chaque fichier gardé a l'empreinte du manifeste,
   qu'il n'y en a aucun de plus et que la licence est là. Au moindre écart, rien n'est posé. Les
   sources vont dans `tiers/sources/NOM`, **hors dépôt** (`.gitignore`) ; `compiler`, `jeux` et
   `essayer` les téléchargent d'eux-mêmes s'il le faut.
2. **On ne modifie jamais ces sources.** `tiers/tiers.sh verifier` refuse une source téléchargée
   changée, tout fichier de `tiers/` hors de la convention, un commit incomplet, une licence qui n'est
   pas celle de la version épinglée et une autre version écrite ailleurs (`THIRD_PARTY.md`, Dockerfile,
   fichiers cités par `aussi=`). La CI le lance, flux `tiers.yml`, sans réseau ; `--essai` prouve que
   chaque faute est bien refusée.
3. **Une adaptation va dans notre code**, réécrite en C23 (`-std=c23 -Wall -Wextra -Wpedantic
   -Werror`, gcc-14 et clang-18). Elle le dit en tête de fonction (« adapté de RTKLIB-EX 2.5.1,
   `src/rtcm2.c`, `decode_word` »), garde la mention de copyright d'origine en tête du fichier et est
   inscrite à `THIRD_PARTY.md`, comme emprunt provisoire à remplacer.
4. **RTKLIB-EX et MRTKLIB ne sont jamais liées à nos programmes.** On les compile à part, dans leur
   propre langage (C99 et C11), pour les essais seulement. Si l'une devient un moteur, elle sera
   appelée de l'extérieur par son lanceur, toujours sans être liée.
5. **Salle blanche du caster** : le code de flux et de caster NTRIP (`stream.c`, `streamsvr.c`,
   `str2str` ; `mrtk_stream.c`, `mrtk_streamsvr.c`, `apps/str2str`) n'est jamais lu pour le caster.
6. MRTKLIB reste épinglée au **même commit** que celui que compile `vbsd`
   (`tiers/vbsd/Dockerfile`) : `verifier` refuse sinon. Les deux changent dans la même PR.
7. **zlib.** MRTKLIB la demande depuis la v0.7.21 (lecture des `.gz`) ; le Makefile de `vbsd` ne la lie pas.
   `-lz` est ajouté dans **notre** recette (`tiers/vbsd/Dockerfile`, variable `MRTKLIB_LIB` de `make`), jamais
   dans le code de l'auteur. Noté aussi dans `mrtklib/ORIGINE` (clé `demande`).

Ce qui est gardé de chaque source (et donc vérifié) : sources, en-têtes, programmes en ligne de
commande, fichiers de construction, licences, et pour RTKLIB-EX ses données d'essai publiques
(`test/data/rinex`, `test/data/rcvraw`). Pas les binaires (DLL, `.so`, `.exe`), ni les interfaces
graphiques, ni les grosses données d'essai de MRTKLIB. La liste exacte est la partie
`selection` de leur `recette.sh`.

## Commandes

```bash
tiers/tiers.sh liste                     # les logiciels rangés ici et leur version
tiers/tiers.sh verifier                  # sans réseau : fichiers, versions, manifestes, licences
tiers/tiers.sh --essai                   # le contrôle lui-même : chaque faute est refusée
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

Si le rapport convient : `tiers/tiers.sh adopter mrtklib v0.7.21` (réécrit `ORIGINE` et le
manifeste, et prévient si le texte de la licence a changé), puis une PR qui ne porte que cette mise à jour,
avec les fichiers que `verifier` signale (pour MRTKLIB, `tiers/vbsd/Dockerfile`, `THIRD_PARTY.md` et
`moteurs.c`) et le rapport rangé dans `tiers/rapports/`. Le rapport **détecte** un changement, il ne dit pas quelle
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
| [`rapports/mrtklib-v0.7.19-v0.7.20.md`](rapports/mrtklib-v0.7.19-v0.7.20.md) (15/12/2026) | identique sur les 8 fichiers des 6 jeux (voir la limite des jeux plus haut) ; **adoptée le 15/12/2026** avec `vbsd` |
| [`rapports/mrtklib-v0.7.20-v0.7.21.md`](rapports/mrtklib-v0.7.20-v0.7.21.md) (29/12/2026) | identique sur les 8 fichiers des 6 jeux ; stations virtuelles de `vbsd` identiques au bit près sur 9 couples simulés et en RTCM ; **adoptée le 29/12/2026** avec `vbsd` ; demande zlib |
