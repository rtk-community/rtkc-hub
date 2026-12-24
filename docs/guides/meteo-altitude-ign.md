# Météo GNSS : la correction d'altitude (et ce que l'IGN y apporte)

État : **code écrit et essayé sur des données synthétiques ; aucun essai sur de vraies données ; tout est éteint par
défaut.** Fichiers : `c/rtkc-hub/src/meteo_alt.c` et `.h`, essais `c/rtkc-hub/tests/test_meteo_alt.c`, fuzz
`c/rtkc-hub/fuzz/fuzz_meteo_alt.c`, construction `c/rtkc-hub/mk/meteo_alt.mk`. Suite de
`docs/guides/fonction-meteo-gnss.md`.

## 1. Pourquoi

L'IGN n'est **pas** une source météo (décision de conception du propriétaire). Ce qu'il apporte au pack météo,
c'est de quoi **ramener une valeur à l'altitude de l'antenne de la base**.

Une pression donnée par une station météo, ou par un modèle, se rapporte à l'altitude de **cette station** ou du
**terrain de ce modèle**. Pour le retard sec de la troposphère (ZHD), 1 hPa d'erreur vaut environ 2,3 mm. Or la
pression baisse d'environ 1 hPa tous les 8 à 9 m près du niveau de la mer. Un écart de 100 m entre la source et
l'antenne fausse donc la pression de plus de 10 hPa, soit plus de 24 mm de retard sec : c'est l'erreur dominante,
bien avant le choix de la source. Les rapports de recherche le confirment : la « pression de surface » d'Open-Meteo
est calculée à partir de la pression mer, de la température à 2 m et d'un relief de 90 m ; Météo-France donne la
pression à l'altitude de la station.

## 2. Forme choisie, et pourquoi

Le socle (`meteo_sources.h`) accueille des **modules** : un module est un analyseur de réponse réseau, rangé dans
`MH_METEO_MODULES`. Un calcul d'altitude ne fait aucun appel réseau et n'analyse aucune réponse : l'y ranger serait
mentir sur ce que c'est (il apparaîtrait dans la liste des sources, avec un réglage d'adresse, de débit, de quota
qui n'ont aucun sens pour lui).

Choix : **une bibliothèque**, `meteo_alt.c/.h`, que les modules (ou le socle) appellent **après** avoir analysé une
réponse. Elle prend une `mh_meteo_obs` (pression, température, altitude de la source) et rend une autre
(altitude de l'antenne) avec la qualité de la correction. Elle n'ajoute **rien** à `meteo_sources.c` : aucun fichier
de l'agent du socle n'est touché. Son réglage a sa propre forme JSON (`mh_malt_reglage_de_json` / `_vers_json`) :
le socle le range sous la clé de son choix.

Dépendances : `geoide.c` (ondulation du géoïde, RAF20 et les autres : **réutilisé, pas recodé**), `relief.c`
(relief IGN : réutilisé). Aucun appel au réseau, aucune donnée téléchargée.

## 3. Les altitudes, sans rien deviner

| Altitude | D'où elle vient | Sinon |
|---|---|---|
| **Antenne** | hauteur ellipsoïdale de la base moins l'ondulation du géoïde (`mh_malt_antenne`, géoïde automatique ou choisi) | refus `geoide` (grille absente, hors grille…), avec la raison de `geoide.h` |
| **Source** | celle que la source donne (`h_ref_m`) : station météo, ou terrain du modèle | le sol du **relief IGN installé** à la position de la source (`mh_malt_terrain`) |
| Sol IGN | RGE ALTI 5 m ou BD ALTI 25 m déjà installés par l'altimétrie du hub (`docs/hub-c/altimetrie.md`) | refus `relief_non_installe` (aucun dossier IGN) ou `relief_hors_couverture` (aucune dalle) |

Points à retenir :

- La pression d'une source se rapporte à **l'altitude propre de la source**. Si elle la donne, c'est celle-là qu'on
  emploie, **pas** le sol IGN : le relief de 90 m d'Open-Meteo et le sol IGN à 5 m diffèrent de plusieurs mètres,
  et c'est le premier qui a servi à calculer la pression.
- Le sol IGN sert seulement quand la source ne donne pas d'altitude. Il remplace alors l'altitude du capteur par
  celle du sol (différence de quelques mètres, un baromètre étant près du sol) ; la valeur le dit (`origine_h_source` =
  `relief_ign`).
- Le relief IGN est en NGF-IGN69 ; l'antenne avec RAF20 aussi. Hors de France, ou si RAF20 manque, le relief IGN
  est de toute façon absent : refus. Un écart de système d'altitude entre une source et l'antenne (de l'ordre du
  mètre ou moins) se range sous l'incertitude du tableau ci-dessous : **non vérifié sur de vraies données**.
- **Jamais d'altitude devinée** : toute altitude manquante, non finie ou hors de -500 m à 9 000 m donne un refus
  avec sa raison.

## 4. Les formules

On ramène la pression de l'altitude `h_s` de la source à l'altitude `h_a` de l'antenne. Constantes : g = 9,80665 m/s²,
R = 287,0531 J/(kg·K), gradient L = 0,0065 K/m (atmosphère standard internationale).

**Méthode « standard »** (atmosphère standard seule, la température réelle n'entre pas) :

    p_a = p_s × ( T(h_a) / T(h_s) ) ^ n ,   T(h) = 288,15 − 0,0065 h ,   n = g / (R × L) ≈ 5,2559

**Méthode « température »** (hypsométrique avec la température **réelle** de la source, en kelvins, même gradient) :

    T_a = T_s − 0,0065 × (h_a − h_s)       p_a = p_s × ( T_a / T_s ) ^ n

Quand la température réelle est celle de l'atmosphère standard, les deux méthodes donnent la même valeur (essai).
La forme classique `p_a = p_s × exp(−g Δh / (R T_moyenne))`, avec la température moyenne de la couche, donne le même
résultat à mieux que 1e-4 près sur 1 000 m (essai) : on a gardé la forme à gradient parce qu'elle est exacte pour un
gradient constant.

**Différence entre les deux** : « standard » suppose que l'air est à la température d'un jour standard ; « température »
part de celle qu'on a mesurée. Un air plus chaud est plus léger : la pression baisse moins vite avec l'altitude, donc
la correction est plus petite. Le tableau chiffre cet effet. **Réglage `methode`** : `auto` (défaut : « température » si
la source en donne une, sinon « standard ») ; `standard` ; `temperature` (refus si la température manque : jamais de
repli en silence). La méthode **réellement employée** est toujours rendue.

**Température** : `T_a = T_s − 0,0065 × (h_a − h_s)`. Indicatif : la température n'entre pas dans le retard sec.
**Humidité relative** : elle ne se corrige pas par ce calcul ; une observation corrigée n'en porte plus (`a_rh` faux).
**Humidité de l'air** : la vapeur d'eau rend l'air un peu plus léger (température virtuelle) ; ce calcul l'ignore.
Effet **non chiffré ici**, à mesurer sur de vraies données.

## 5. Incertitude attendue

Calculée par l'essai `c/rtkc-hub/tests/test_meteo_alt.c` (la source est à 1200 m, atmosphère standard de ce niveau ; l'antenne
est plus basse de la valeur de la première colonne) ; l'essai **relit ce tableau** et échoue s'il n'est plus celui
que le code calcule (`build/test-meteo-alt-san --tableau`). Le retard sec est approché par 2,277 mm par hPa
(coefficient de Saastamoinen, à une latitude moyenne).

- *Colonnes 3 à 5* : l'effet d'une température réelle 15 K plus froide ou plus chaude que la standard. C'est
  **l'incertitude de la méthode « standard »** si on ne connaît pas la température.
- *Colonne 6* : l'incertitude **de la méthode « température »** : plus grand écart entre la valeur corrigée (gradient de
  6,5 K/km) et celle qu'on aurait avec un gradient de 0 (couche isotherme) ou de 9,8 K/km (adiabatique sec) : ce sont les
  bornes physiques d'une couche stable ou neutre. Une couche très instable près du sol, ou une inversion forte, peut
  sortir de ces bornes : **non couvert**.
- L'incertitude rendue **ne contient pas** l'erreur de la pression de la source elle-même.

<!-- tableau-debut -->
| Antenne plus basse de (m) | Correction, atmosphère standard (hPa) | Correction avec une température 15 K plus froide (hPa) | idem 15 K plus chaude (hPa) | Écart entre ces deux extrêmes (hPa) | Incertitude du gradient, 0 à 9,8 K/km (hPa) | Retard sec correspondant à la correction standard (mm) |
|---:|---:|---:|---:|---:|---:|---:|
| 0 | +0.00 | +0.00 | +0.00 | 0.00 | 0.00 | +0.0 |
| 5 | +0.53 | +0.56 | +0.51 | 0.06 | 0.00 | +1.2 |
| 10 | +1.07 | +1.13 | +1.02 | 0.11 | 0.00 | +2.4 |
| 25 | +2.68 | +2.83 | +2.54 | 0.29 | 0.00 | +6.1 |
| 50 | +5.36 | +5.66 | +5.08 | 0.58 | 0.00 | +12.2 |
| 100 | +10.74 | +11.35 | +10.19 | 1.16 | 0.01 | +24.5 |
| 200 | +21.59 | +22.82 | +20.48 | 2.34 | 0.05 | +49.2 |
| 300 | +32.55 | +34.41 | +30.87 | 3.54 | 0.12 | +74.1 |
| 500 | +54.78 | +57.96 | +51.93 | 6.02 | 0.33 | +124.7 |
| 1000 | +112.30 | +118.98 | +106.33 | 12.65 | 1.38 | +255.7 |
<!-- tableau-fin -->

Lecture : sous 25 m d'écart la correction est sûre à quelques dixièmes de hPa (moins de 1 mm de retard sec) quelle que
soit la méthode ; à 100 m, ignorer la température réelle coûte jusqu'à 1,2 hPa (environ 3 mm) ; à 500 m, 6 hPa
(environ 14 mm) ; à 1 000 m, 12,6 hPa. Au-delà de quelques centaines de mètres, la correction devient plus grosse que
ce qu'on veut mesurer : mieux vaut refuser.

## 6. Le plafond d'écart d'altitude

Au-delà d'un écart `|h_antenne − h_source|` réglé, on **refuse** de corriger (raison `ecart_trop_grand`) : la
valeur n'est pas gardée, ni sous l'étiquette de la source, ni sous celle de l'antenne.

- Réglage `ecart_max_m` : de 0 à 5 000 m.
- **Valeur par défaut : 0.** Aucune valeur n'est inventée : tant que l'administrateur n'a pas choisi, seule une
  source déjà à l'altitude de l'antenne passe. Il choisit d'après le tableau de la section 5 : le plafond est
  l'écart à partir duquel l'incertitude (colonnes 5 ou 6) dépasse ce qu'il accepte, par exemple 1 hPa, soit environ
  2,3 mm de retard sec.
- La borne de 5 000 m n'est qu'un garde-fou technique (altitudes admises : -500 à 9 000 m).

## 7. Pour l'administration (ce que l'écran doit lire)

L'écran est géré par l'agent du socle. Il lit :

- le **réglage** (`mh_malt_reglage_vers_json`) : `{"ecart_max_m": 0, "methode": "auto"}` ; lecture stricte ; plafond
  hors bornes, champ inconnu : refusé (retour au défaut) ;
- pour **chaque valeur** (`mh_malt_corr_json`), un objet avec : `corrigee` (vrai/faux), `etat` (`ok`, `entree`,
  `altitude`, `temperature`, `ecart_trop_grand`, `resultat`, `relief_non_installe`, `relief_hors_couverture`,
  `relief`, `geoide`), `avant`, `apres`, `h_source_m`, `h_antenne_m`, `ecart_m` (négatif : antenne plus basse),
  `plafond_m`, `methode` (`standard` ou `temperature`), `origine_h_source` (`source` ou `relief_ign`), `geoide`
  (identifiant du géoïde de l'altitude de l'antenne, rempli par l'appelant), `incertitude` (hPa pour la pression,
  K pour la température), `incertitude_complete` (faux pour « standard » : la température réelle n'y entre pas).
  Pour un refus, `avant` et `apres` n'existent pas.

La table `meteo_obs` du socle garde `h_ref_m` ; après correction, c'est l'altitude de l'antenne. Où garder le reste
(écart, méthode, origine) est une décision du socle : les champs sont prêts.

## 8. Étude : le RGP de l'IGN comme contrôle croisé en France (documentation seule)

**Aucun code, aucun téléchargement, aucun appel à `geoservices.ign.fr` ni `data.geopf.fr`.** Une recherche web a été
faite ; les pages elles-mêmes n'ont **pas** été lues. Tout ce qui suit est donc **non vérifié, à lire à la source**.

Ce que la recherche laisse entendre (sources secondaires, à confirmer) :

- le RGP (réseau GNSS permanent) est le réseau français de stations permanentes de l'IGN ; ses données brutes sont
  archivées et mises à disposition en RINEX (la version 2 abandonnée au profit de la version 3 à partir de juillet 2025,
  d'après un compte rendu du CNIG de mars 2025) ; la diffusion se ferait par FTP et HTTPS, en lien avec EPOS ;
- les **métadonnées** (sitelogs au format IGS, avec position, antenne, récepteur) sont produites par l'équipe RGP.

Ce que le RGP pourrait apporter, **en complément du contrôle EPN déjà présent** (`tro_epn.c`) :

1. **Contrôle de position de la base** : comparer la position et la hauteur d'antenne d'une base du hub à une station
   RGP voisine (la liste des stations et leurs coordonnées viennent des sitelogs) ;
2. **Contrôle de la troposphère** : le RGP est dense en France, plus que l'EPN ; une station proche pourrait servir
   de référence au contrôle croisé du ZWD, là où aucune station EPN n'est à moins de 60 km. Il faudrait que le RGP
   publie un produit troposphérique ou que le hub calcule le sien à partir des RINEX : **à lire à la source** ;
3. **Aide à l'altitude** : la hauteur ellipsoïdale d'une station RGP donne un point fixe pour vérifier la chaîne
   « hauteur ellipsoïdale − géoïde RAF20 = altitude NGF » de la section 3.

Restent **à vérifier à la source avant toute ligne de code** : la liste des stations et leur état ; la licence et les
conditions d'usage (citation de l'IGN, usage commercial) ; l'adresse exacte, le protocole et le débit permis ; si les
RINEX demandent une inscription ; la fréquence et le retard de diffusion (temps réel ou différé ?) ; la
disponibilité d'un produit troposphérique ; la compatibilité avec nos règles (`AGENTS.md` § 5 : désactivé par
défaut, accord du propriétaire, lecture seule).

Sources de la recherche (non lues en entier) : compte rendu du groupe de travail du CNIG du 18/03/2025
(`cnig.gouv.fr`, `gt_gp_2025-03-18_cr.pdf`), bilan GNSS d'EPOS-France 2023 (`epos-france-2023.sciencesconf.org`),
exemple de sitelog IGS (`files.igs.org/pub/station/log/`).

## 9. Ce qui est essayé, ce qui ne l'est pas

Essayé (`c/rtkc-hub/tests/test_meteo_alt.c`, sous ASan/UBSan, gcc-14 et clang-18, valgrind) :

- comparaison à la forme fermée de l'atmosphère standard (64 couples d'altitudes) et à la valeur du tableau publié
  (898,75 / 794,95 / 701,09 hPa à 1 000 / 2 000 / 3 000 m) ;
- comparaison à la formule hypsométrique, 48 cas ; aller-retour à 1e-9 ; gradient nul et limite continue ;
- écart nul, négatif, très grand ; altitudes aberrantes, NaN, infinis ; pression et température hors bornes ;
  température absente ; plafond ; réglage JSON strict ;
- relief : **raster IGN synthétique** (100 × 100 points à 5 m en Lambert-93, fonction affine), dossier absent,
  dossier vide, point hors dalle ; géoïde : grille **GTX synthétique** affine, grille absente, hors grille ;
- fuzz : `c/rtkc-hub/fuzz/fuzz_meteo_alt.c` (nombres bruts et réglage JSON).

**Non essayé** : toute donnée réelle (RGE ALTI, RAF20, Open-Meteo, Météo-France) ; l'effet de l'humidité ; l'écart de
système d'altitude entre une source et l'antenne ; le branchement dans les modules et dans l'écran (agent du socle).

## 10. À vérifier

1. Le relief IGN fourni et le sol que la source a utilisé : sur de vraies données, de combien diffèrent-ils au point de
   grille (Open-Meteo : `elevation` de la réponse contre RGE ALTI) ? Le champ `elevation` d'Open-Meteo est-il bien
   l'altitude à laquelle `surface_pressure` se rapporte (rapport de recherche : à vérifier) ?
2. Quel est le système d'altitude des stations de Météo-France (NGF-IGN69 ou autre) ?
3. Le choix du plafond par l'administrateur : valeurs conseillées à fixer après un banc sur données réelles
   (protocole commité seul avant mesure, `AGENTS.md` § 4 ter).
4. L'effet de la vapeur d'eau (température virtuelle) sur la correction.
5. L'accès, la licence et la forme des données du RGP (section 8).
6. Le branchement : qui appelle `mh_malt_corriger_obs`, où se rangent écart, méthode et origine dans `meteo_obs`.
