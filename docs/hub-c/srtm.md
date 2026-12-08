# Hauteur des rovers au-dessus du sol (carte du relief SRTM, hub C)

Décision du propriétaire du 13/12/2026 : « oui ajoute la carte SRTM ». Le hub C remplit le champ
`agl_m` de `GET /api/v1/rovers/motion` (hauteur du rover au-dessus du sol, en mètres), qui restait
toujours nul. **Propre au hub C** : le hub Rust n'a ni cette route ni ce champ.

Depuis les modèles d'altitude ([altimetrie.md](altimetrie.md)), le relief peut aussi venir de l'IGN
ou de Copernicus, avec le géoïde propre à chaque source ; sans réglage, le comportement décrit ici
reste celui du hub (tuiles SRTM de `MH_SRTM_DIR`).

## Ce que fait le hub

- `agl_m` = altitude GGA du rover (`rover_sessions.last_alt`, déjà reçue du caster) − altitude du
  sol sous sa position (`sessions.lat`, `lon`), lue dans les tuiles du relief par **interpolation
  bilinéaire** des quatre points voisins. Arrondie au décimètre. `agl_ground_m` donne l'altitude du
  sol utilisée.
- Rien de nouveau n'est collecté ni gardé : calcul à la lecture, pour les sessions en cours.
- **Réglage éteint par défaut** : « Hauteur des rovers au-dessus du sol », Système › Serveur ›
  Conservation (`GET`/`PUT /api/v1/rovers/agl/settings`, clé `rovers:agl` de la table `settings`).
  Il ne vaut que si « Deviner le type des rovers » est allumé. L'allumer et l'éteindre est écrit au
  journal de modération (avec le compte) et au journal du hub (sans le compte). L'éteindre ferme les
  tuiles ouvertes ; il n'y a rien d'autre à effacer.
- **Jamais de chiffre inventé** : sans valeur sûre, `agl_m` est nul et `agl_reason` dit pourquoi :

| `agl_reason` | sens |
|---|---|
| `eteint` | réglage éteint (ou valeur du réglage illisible) |
| `dossier_absent` | `MH_SRTM_DIR` n'est pas réglé sur la machine |
| `tuile_absente` | la tuile de cette position n'est pas installée |
| `tuile_illisible` | tuile de mauvaise taille, pas un fichier ordinaire, illisible ou tronquée |
| `point_vide` | un des quatre points voisins est vide dans la tuile (-32768) |
| `valeur_hors_bornes` | un point voisin est hors de -12 000 à 9 000 m |
| `pas_d_altitude` | le rover n'a pas envoyé d'altitude |
| `pas_de_position` | la session n'a pas de position |
| `position` | position hors de la tuile (ne devrait pas arriver) |
| `cote_incertaine` | près d'une côte (milieu « inconnu »), le sol est sous le niveau de la mer : on ne sait pas si le rover est sur l'eau |

En mer (milieu « mer » d'après les fonds de carte du hub), le fond marin des tuiles compte pour 0 :
la hauteur est prise au-dessus de la surface. Sur terre, une altitude négative est gardée (polders,
mer Morte). Un drone (milieu « air ») prend le milieu du sol sous lui.

## Tuiles : origine, licence, installation

Format : tuiles `.hgt` de 1° × 1° nommées d'après leur coin sud-ouest (`N45E006.hgt`), 3601 × 3601
points (SRTM1, 1 seconde d'arc, environ 30 m) ou 1201 × 1201 (SRTM3, environ 90 m), entiers 16 bits
gros-boutistes, -32768 = vide, mètres au-dessus du géoïde EGM96. **Aucune tuile complète n'est dans
le dépôt** (seul un extrait de 2 Ko sert aux essais, `c/rtkc-hub/tests/donnees/srtm/`).

L'administrateur de la machine les installe à la main, jamais le hub tout seul :

```sh
python3 -I deploy/srtm/installer-tuiles.py --dossier /var/lib/rtkc/srtm --zone 42 51 -5 9 --max 130
# puis, dans l'environnement du hub C : MH_SRTM_DIR=/var/lib/rtkc/srtm (chemin absolu)
```

Source par défaut : le jeu public **Terrain Tiles** (AWS Open Data, Mapzen ; licence de la
documentation CC-BY-4.0), tuiles « skadi », <https://elevation-tiles-prod.s3.amazonaws.com/skadi/>.
Même disposition que les tuiles SRTMGL1 de la NASA, mais **plusieurs sources** selon les pays
(documentation du jeu : <https://github.com/tilezen/joerd/blob/master/docs/data-sources.md>,
commit `0b867651`) :

- **SRTM** (NASA/NGA, distribuée par l'USGS) : **domaine public** ; crédit demandé « SRTM data
  courtesy of the U.S. Geological Survey ». C'est la source dans la plus grande partie du monde
  (vérifié pour l'extrait d'essai, au Maroc, dans la base des emprises du jeu).
- **EU-DEM** (Agence européenne pour l'environnement, programme Copernicus) dans la plupart des pays
  d'Europe, **dont la France** : usage libre avec la mention « Produced using Copernicus data and
  information funded by the European Union - EU-DEM layers ». EU-DEM est lui-même fait de SRTM et
  d'ASTER GDEM.
- 3DEP (États-Unis), ETOPO1 (fond des mers), GMTED, ArcticDEM, et des sources nationales (Australie,
  Autriche, Canada, Mexique, Norvège, Nouvelle-Zélande, Royaume-Uni), chacune avec sa mention.

Le script écrit ces crédits dans `SOURCES.txt` du dossier ; le back-office les affiche sous le
réglage. Des tuiles SRTM de la NASA elles-mêmes (SRTMGL1 ou SRTMGL3 v3, LP DAAC, compte Earthdata
gratuit) peuvent être copiées à la main dans le dossier : le hub les lit de la même façon.

Intégrité vérifiée par le script : empreinte ETag du serveur (MD5, ou MD5 des morceaux de 8 Mio),
puis CRC32 et longueur du gzip, puis taille exacte ; écriture atomique (fichier temporaire,
`fsync`, renommage). Essayé pour de vrai le 13/12/2026 sur `N31W008` (ETag en 2 parties vérifié,
tuile identique à un téléchargement séparé).

Lecture par le hub (entrée extérieure) : nom vérifié caractère par caractère, fichier ordinaire de
taille exacte (un tube nommé ne bloque pas), lecture bornée par `pread` de 4 octets par ligne (pas de
`mmap` : une tuile tronquée pendant la lecture donne `tuile_illisible`, pas un arrêt du hub), 16 tuiles
ouvertes au plus, aucune donnée de tuile en mémoire ; une tuile est rouverte au bout de 5 minutes
(remplacement pris en compte), une tuile absente recherchée au bout d'une minute.

## Altitudes et géoïde : ce qui est juste, ce qui ne l'est pas

Les deux altitudes sont rapportées **au géoïde**, pas à l'ellipsoïde :

- les tuiles sont au-dessus du géoïde **EGM96** ;
- l'altitude GGA (champ 9 de la phrase NMEA 0183) est, par la norme, une altitude **au-dessus du
  niveau moyen de la mer**, c'est-à-dire du géoïde **du récepteur** (EGM96 sur un u-blox F9P, voir
  `docs/rover/audit-sw-maps.md`). Le hub ne la convertit donc pas : il n'y a pas d'ondulation du
  géoïde à retrancher. Le hub ne reçoit pas l'écart géoïde-ellipsoïde (champ 11 de la GGA) : l'API du
  caster ne transmet que l'altitude.

Erreurs à attendre, de la plus grosse à la plus petite :

| cause | ordre de grandeur | sens |
|---|---|---|
| Récepteur hors norme qui met la hauteur **ellipsoïdale** dans le champ 9 (écart géoïde annoncé à 0) | l'ondulation du géoïde : **+45 à +55 m en France** (de -106 à +85 m dans le monde) | `agl_m` trop grand d'autant ; le hub ne peut pas le voir |
| Relief : SRTM mesure le **dessus** de ce qui couvre le sol (arbres, bâtiments), pas la terre nue | jusqu'à la hauteur des arbres (10 à 30 m en forêt) | `agl_m` trop petit sous les arbres |
| Précision des tuiles | SRTM : 16 m au plus pour 90 % des points (spécification de la mission), souvent 5 à 10 m ; plus en montagne et sur les pentes raides ; EU-DEM : quelques mètres | les deux sens |
| Interpolation entre points espacés de 30 m (90 m en SRTM3) | quelques mètres sur un relief marqué | les deux sens |
| Géoïde du récepteur autre qu'EGM96 (EGM2008, grille grossière) | moins d'un mètre en général, quelques mètres en montagne | les deux sens |
| En mer : marée et houle (la surface est prise au géoïde) | quelques mètres selon la côte | les deux sens |
| Altitude (`last_alt`, écrite toutes les 15 s) et position de la session prises à des instants voisins | négligeable à l'arrêt ; quelques mètres pour un drone qui monte vite | les deux sens |

Conclusion : `agl_m` est juste **à une dizaine de mètres près** pour un récepteur qui respecte la
norme NMEA. Il suffit pour distinguer un drone en vol d'un rover posé, pas pour un usage de sécurité
aérienne ni de topographie.

Si le propriétaire veut aller plus loin (décision à prendre) : faire transmettre par le caster
l'écart géoïde-ellipsoïde du champ 11 de la GGA (modification du caster, à proposer en amont), puis
reconnaître les récepteurs hors norme avec une grille EGM96 (NGA, domaine public).

## Essais

- `tests/test_srtm.c` (`make check`, `make valgrind`) : extrait d'une **vraie** tuile SRTM1 (Toubkal)
  comparé à un oracle indépendant calculé sur la tuile entière (`tests/donnees/srtm/oracle.py`), et
  cas **synthétiques** (plan incliné, vide, hors bornes, mer, bords, noms, tailles, tube nommé,
  dossier, tuile tronquée ou remplacée, cache borné, comptage).
- `fuzz/fuzz_srtm.c` (`make fuzz`) : noms de fichier, contenu de tuile et position quelconques.
- `tools/essai_rovers_agl.py` (`make essai-rovers-mouvement`) : de bout en bout, hub C et base
  jetable.
- `deploy/srtm/test_installer_tuiles.py` : le script d'installation contre un serveur local.
- `scripts/test-hub-agl-ui.cjs` : le réglage dans la page.
