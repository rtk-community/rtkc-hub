# VBS+ : réglage de la veille et rovers à trois constellations — protocole (écrit avant toute mesure)

Mission « VBS+ : réglage de la veille et rovers à trois constellations » (décision du propriétaire du
29/11/2026). Branche `travail/veille-3c`, partie du `main` de `rtk-community/rtkc-hub`
(commit `b3b9bf0d`, qui contient déjà le VBS+ et ses deux missions sur données réelles). Ce
protocole est commité **seul, avant la première mesure** de cette mission sur cette base. Il fixe ce qui change, ce qui est
mesuré, les critères chiffrés, les jours de réglage et les jours d'épreuve. **S'il est modifié après qu'un
résultat de l'épreuve a été vu, le passage concerné est brûlé** : il est noté comme tel dans le rapport et ne
compte plus dans les critères. Une précision écrite avant le gel est permise ; elle est datée et commitée seule.

Ce qui a été regardé avant d'écrire ce protocole, et rien d'autre :

- les résultats déjà publiés (`docs/reel/resultats.md` § 5.1, `docs/reel/resultats-2.md` § 7 et § 11) ;
- le code du dépôt (ce que le simulateur, le cœur réseau et les deux rovers d'évaluation savent faire de GLONASS
  et de BeiDou) ;
- les listes de fichiers de l'archive du RGP, et **l'en-tête seulement** (8 premiers kilo-octets) du fichier à
  30 s de chaque station pour le 26 novembre 2026 (jour 330) : récepteur, antenne, position approchée, signaux
  enregistrés. Aucune mesure des réseaux et des jours ci-dessous n'a été lue, aucun passage n'y a été joué.

Les règles appliquées sont celles d'AGENTS.md § 4 bis (C23 : gcc-14 et clang-18 stricts, ASan, UBSan, fuzz des
entrées nouvelles) et § 4 ter (protocole commité seul, critères chiffrés, jours d'épreuve jamais vus, gel par un
commit « gel : », épreuve lancée une seule fois, fausses fixations par épisode avec intervalle de confiance et
par tranche de distance, aucune moyenne qui cache un mauvais cas), et celles du texte de la mission (deux rovers
d'évaluation, conclusions retenues seulement s'ils s'accordent).

**Histoire de ce texte, à dire.** Ce protocole a d'abord été commité le 29/11/2026 sur l'ancien dépôt
(non publié, commit `f94f8283`), d'où j'étais parti par erreur : sa base avait 503 commits de
retard sur le `main` de référence. Il y disait à tort que les § 4 bis et 4 ter d'AGENTS.md n'existaient pas. Le
texte est repris ici tel quel, à trois corrections près : cette phrase, la base de la branche, et le commit du
binaire de départ. **Aucun critère, aucun jour, aucun réseau n'a changé.**

Entre les deux commits, des **essais d'outil** ont tourné sur l'ancienne base, tous sur des jeux de réglage :
le début de la remesure du § 2 (fausses alertes de la mesure M1), un passage simulé calme par maille (graine 1),
un passage court et six passages du jour de réglage du 19 novembre, un contrôle des phases BeiDou le même jour.
Leurs chiffres ne comptent pas : tout est rejoué sur cette base, et le rapport le dit. Aucun jour d'épreuve n'a
été téléchargé ni ouvert, et la graine d'épreuve du banc simulé n'a pas été jouée.

*Précision du 29/11/2026, avant toute mesure sur cette base.* La branche s'appelle `travail/veille-3c` : les
mêmes quatre premiers commits avaient été poussés sous le nom `travail/veille-trois-constellations` avec une
ligne de message interdite par la règle du dépôt (un identifiant de modèle) ; ils ont été refaits ici à
l'identique, sans cette ligne, à la demande du propriétaire. Rien d'autre ne change.

## 1. Ce qui change dans le réglage livré (décidé, non soumis à l'épreuve)

| Réglage de la veille du VBS+ | Avant | Après |
|---|---:|---:|
| Bruit de mesure supposé par le filtre (`sigma_if_m`) | 6 mm | **12 mm** |
| Seuil en plan au-delà duquel une base est écartée (`base_plan_m`) | 2,5 cm | **2,0 cm** |
| Seuil en hauteur (`base_haut_m`) | 4,5 cm | 4,5 cm (inchangé) |

Tout le reste du réglage livré est inchangé (liste du § 1 de `protocole-2.md`). La veille adaptative reste
éteinte. Dans ce document, « ancienne veille » désigne 6 mm et 2,5 cm, « nouvelle veille » 12 mm et 2,0 cm.
L'ancienne veille se rejoue avec le même binaire par `--reglage sigma_if_m=0.006 --reglage base_plan_m=0.025`.

**Nouvelle règle d'acceptation** (décision du propriétaire) : aucune fausse fixation de plus, passage par
passage, pour les rovers à deux constellations ou plus ; moins de fausses fixations au total. Les rovers GPS
seul sont un cas toléré : ils sont mesurés et rapportés, sans critère.

Lecture de la règle, fixée ici :

- **unité de comparaison** : un passage et un profil de rover (§ 3.3), toutes les stations-rovers de ce
  profil dans ce passage réunies ; on compte les **époques de fausse fixation de la voie VBS+** ;
- **« aucune de plus »** : aucune unité des profils à deux ou trois constellations n'a plus d'époques de
  fausse fixation avec la nouvelle veille qu'avec l'ancienne ;
- **« moins au total »** : la somme sur ces unités est strictement plus petite avec la nouvelle veille (sur le
  banc simulé : pas plus grande, le § 5.1 y ayant mesuré l'égalité) ;
- la règle est jugée pour chacun des deux rovers d'évaluation ; elle n'est dite « tenue » que si elle l'est pour
  les deux. Le total général (GPS seul compris) est donné à côté.

Les trois passages réels de rovers GPS seul qui empirent (22 → 64, 23 → 39, 0 → 10) vont dans « Limites
connues » du README de `c_port/vbs-plus`, avec leur cause.

## 2. Partie 1 : remesure du § 5.1 avec le réglage livré changé

Ce sont les **mêmes jeux** que le § 5.1 de `docs/reel/resultats.md` : ils ont servi à choisir le réglage. Ce
n'est donc **pas une épreuve** ; c'est une remesure avec le code d'aujourd'hui, pour que les chiffres publiés
soient ceux du réglage livré. Constellations du service : GPS et Galileo, comme alors.

| Mesure | Jeu (le même qu'au § 5.1) | Ancienne et nouvelle veille |
|---|---|---|
| M1. Fausses alertes, veille seule | 8 réseaux de 7 bases ; 14 novembre, 96 passages (12 heures) ; 20 janvier, 48 passages (6 heures) | les deux |
| M2. Passages réels sans panne | 14 novembre : 47 passages (04, 10, 16, 22 h) ; 20 janvier : 35 passages (04, 12, 20 h) ; listes reprises des fichiers de la mesure du 23/11 | les deux |
| M3. Banc simulé | 99 passages (11 scénarios, mailles de 30, 60 et 95 km, graines 1 à 3) et 90 passages « trous, bords et sites réels » | les deux |
| M4. Pannes injectées sur le réel | 14 novembre, 4 passages par panne (04, 10, 16, 22 h), six rovers : saut en plan, saut en hauteur, dérive en plan, dérive en hauteur, signal faux | les deux |

M2 à M4 sont jugés par le **premier** rover d'évaluation (celui du § 5.1) et, pour M2 et M4, aussi par le
second. Contrôle de l'outil : l'ancienne veille rejouée par le binaire d'aujourd'hui est comparée, passage par
passage, aux compteurs du binaire de départ de la mission (`main` de référence, commit `b3b9bf0d`) sur les 99 passages simulés ;
tout écart est écrit.

Ce qui est rapporté : le tableau du § 5.1 refait (fausses alertes par passage ; dérive vue à combien de
centimètres ; fausses fixations du VBS+ sous chaque panne ; époques fixées ; passages avec plus, avec moins),
la règle du § 1 lue sur ces jeux, et tout chiffre qui ne retrouve pas celui du § 5.1, avec les deux valeurs.

Mesure ajoutée, sans critère (jeu de réglage) : **la veille seule sur 24 heures** le 14 novembre, les huit
réseaux d'Alsace, ancienne et nouvelle veille : exclusions par base et par jour, et part du temps où une base
saine est hors service (35 % avec l'ancienne veille, mesuré le 28/11 pendant la mission « interférences »).

## 3. Partie 2 : GLONASS et BeiDou

### 3.1 Ce que le code du dépôt sait faire aujourd'hui (constaté à la lecture, avant toute mesure)

| Brique | GLONASS | BeiDou |
|---|---|---|
| Simulateur du dépôt (`ge_sim`) | orbites, éphémérides, canaux de fréquence : oui | oui (24 satellites en orbite moyenne, pas de géostationnaire) |
| Lecture des fichiers (RINEX, éphémérides) | oui | oui |
| Cœur réseau du dépôt (`ge_netrtk`, hors de mes dossiers) | **refusé** (ligne explicite) | prévu (B1I avec B3I ou B2I), jamais essayé par le banc |
| Voies VRS et VBS du dépôt (hors de mes dossiers) | servent ce que le cœur réseau sert : **pas de GLONASS** | à constater |
| Premier rover d'évaluation (ligne de base du dépôt) | mesures utilisées, **entiers jamais fixés** | entiers fixés |
| Second rover d'évaluation (`vp_rover2`, à moi) | ignoré | ignoré |
| Banc (scène simulée, scène réelle, fabrique du VBS+, veille) | ignoré | ignoré |

Rien n'est modifié hors de `c_port/vbs-plus/`, `c_port/ppp-rtk/`, `c_port/rover-integrite/` et `docs/`.

### 3.2 Ce qui est construit, et ses limites dites d'avance

- **Service par défaut inchangé** : GPS et Galileo. Le banc, lancé sans option nouvelle, doit rendre les mêmes
  compteurs qu'avant (critère S0). Les constellations de plus se demandent par une option du banc.
- **Simulateur du banc** : BeiDou (B1I, B3I, B2I) et GLONASS (L1, L2, canaux de fréquence) ajoutés à la scène
  simulée par la configuration du simulateur du dépôt.
- **Rejeu réel** : BeiDou et GLONASS lus dans les fichiers des stations qui les enregistrent, ramenés à une
  antenne nulle comme les autres.
- **BeiDou dans le service** : ajouté au cœur réseau par sa configuration ; les voies VRS, VBS et VBS+ le
  servent comme le GPS et Galileo.
- **GLONASS dans le service** : le cœur réseau le refuse et je n'ai pas le droit de le modifier. Les voies VRS
  et VBS sont mesurées **telles qu'elles sont** : si elles ne servent pas GLONASS, c'est écrit, et un rover
  GPS + Galileo + GLONASS y vaut un rover GPS + Galileo. Pour le VBS+ (mon code), GLONASS est servi **sans
  correction de réseau** : les mesures GLONASS de la base d'ancrage, portées au point du rover (géométrie et
  troposphère du modèle). C'est moins bon qu'une vraie correction de réseau ; c'est dit ici.
- **Entiers GLONASS jamais fixés**, dans aucun des deux rovers (fréquences différentes par satellite, biais
  entre marques de récepteurs). GLONASS n'aide donc que la solution flottante.
- **La veille ne lit que le GPS et Galileo** : elle n'est pas modifiée, c'est son réglage qui est jugé.
- **Second rover d'évaluation** : BeiDou (entiers fixés) et GLONASS (flottant) ajoutés. Sur des mesures GPS et
  Galileo seules, il doit rendre les mêmes compteurs qu'avant (critère S0).

### 3.3 Profils de rover

Chaque station servie comme rover est rejouée sous quatre profils, **à partir des mêmes mesures** (les
constellations en trop sont retirées) et sous le même service : **G** (GPS seul), **GE** (GPS + Galileo),
**GEC** (GPS + Galileo + BeiDou), **GER** (GPS + Galileo + GLONASS). Deux fréquences par constellation
(L1 + L2, E1 + E5b, B1I + B3I, L1 + L2 GLONASS). Les comparaisons entre profils sont donc appariées : même
station, même heure, même service.

## 4. Données

Données publiques seulement (RGP de l'IGN sur `rgpdata.ign.fr`, éphémérides et antennes de l'IGS sur
`igs.bkg.bund.de`), rangées dans `~/rtkc-essais/donnees-reelles/`, jamais dans Git. Rien sur le serveur d'essai, le
la station d'essai, crtk.net ni Centipède. Deux téléchargements à la fois au plus.

### 4.1 Pourquoi deux réseaux nouveaux

Dans les réseaux déjà rejoués, BeiDou manque : 5 bases sur 8 en Alsace, aucune base dans le Languedoc. Au
26 novembre 2026, 100 stations du RGP en métropole enregistrent les quatre constellations à 1 s, mais elles
sont espacées de 40 à 60 km ; **21 seulement ont une voisine à moins de 32 km**, et deux groupes seulement ont
aussi assez de stations autour pour faire un réseau de sept bases : autour de Lille et autour de Paris. Le
choix vient de cette carte, pas d'un résultat.

**Nord** (10 stations) : MELH, MELS, LIL2, MELR, BVOI, BEUG, BUSI, AMNS, EQH2, ATH2.
**Île-de-France** (12 stations) : CHE2, MLVL, IGNP, DHUI, MAGR, CONN, AMIY, ROMY, BOVE, TRBL, ARDN, ATH2.

| Passage | Sept bases | Station-rover : base la plus proche ; situation ; récepteur |
|---|---|---|
| nord-a | MELH MELR BVOI BEUG BUSI AMNS EQH2 | MELS : 11,5 km ; dans le réseau ; Trimble Alloy. LIL2 : 14,5 km ; dans le réseau ; Leica GR50 |
| nord-b | MELS LIL2 BVOI BEUG BUSI AMNS EQH2 | MELH : 11,5 km ; dans le réseau ; Trimble Alloy. MELR : 14,5 km ; **hors de tout triangle** (bord nord) ; Trimble Alloy |
| nord-c | MELH MELR BVOI BUSI AMNS EQH2 ATH2 | BEUG : 43,6 km ; dans le réseau ; Trimble Alloy |
| nord-d | MELH MELR BEUG BUSI AMNS EQH2 ATH2 | BVOI : 48,7 km ; dans le réseau ; Trimble Alloy |
| idf-a | IGNP CHE2 DHUI MAGR CONN BOVE ROMY | MLVL : 11,9 km ; dans le réseau ; Leica GR50 |
| idf-b | MLVL CHE2 DHUI MAGR CONN BOVE ROMY | IGNP : 11,9 km ; dans le réseau ; Septentrio PolaRx5 |
| idf-c | IGNP MLVL DHUI MAGR CONN AMIY ROMY | CHE2 : 29,0 km ; dans le réseau ; Trimble Alloy |

Neuf stations-rovers, quatre profils chacune : 36 rovers par heure notée. Tranches de distance à la base la
plus proche : 10–20 km (MELS, MELH, LIL2, MELR, MLVL, IGNP), 20–30 km (CHE2), 30–50 km (BEUG, BVOI).

Limites à dire dès maintenant : **neuf stations seulement**, toutes en plaine (79 à 205 m), dans deux régions ;
les triangles de bases sont grands (plus grand côté de 60 à 115 km), plus grands que le régime A visé (réseau
dense, 10 à 30 km) : c'est ce que le RGP offre avec quatre constellations. Les récepteurs sont de trois marques
(Trimble, Leica, Septentrio).

### 4.2 Les jours

Tous dans la période où le RGP garde le 1 s en RINEX 3, avec une combinaison hebdomadaire de coordonnées déjà
publiée ; aucun n'a jamais été téléchargé ni rejoué, pour aucun réseau.

| Rôle | Jours (2026) |
|---|---|
| **Réglage** (mise au point de tout ce qui est nouveau) | 19 novembre (323) et 23 novembre (327) |
| **Épreuve** (jamais ouverts avant le gel) | 20, 21, 22, 24 et 25 novembre (324, 325, 326, 328, 329) |

Les jours ne sont pas choisis d'après l'ionosphère : l'indice d'agitation de chaque jour sera calculé sur une
station (commande `vp_banc iono`) et donné dans le rapport, sans servir de critère. **Les fichiers des jours
d'épreuve ne sont téléchargés qu'après le commit du gel.**

Heures notées : quatre par jour, 02, 08, 14 et 20 h (temps GPS) ; chauffe de 15 minutes, une heure notée,
départ à froid du rover toutes les dix minutes, comme dans les missions précédentes. Une station absente du
serveur un jour donné est une station muette ; un passage sans mesure pour sa station-rover est écarté et
compté.

Servent aussi au réglage, et seulement au réglage : le banc simulé avec les graines 1 à 3, l'Alsace du
14 novembre (ENTZ et les cinq bases qui enregistrent BeiDou).

### 4.3 Le banc simulé à quatre constellations

Les 99 passages du banc simulé (11 scénarios, trois mailles, trois graines), avec quatre constellations
simulées, service à quatre constellations, quatre profils par distance. **Réglage** : graines 1 à 3.
**Épreuve** : les mêmes 33 scènes avec la **graine 2911**, jamais jouée.

## 5. Définitions

- **Fausse fixation** : époque fixée à plus de 5 cm en plan ou 10 cm en hauteur de la vérité (coordonnée
  publiée de la station ; vérité exacte en simulation).
- **Épisode** : suite d'époques de fausse fixation d'un même rover et d'une même voie, séparées de 60 s au plus.
- **Intervalles à 95 %** : bootstrap par jour (10 000 tirages, graine 20261129) pour les écarts entre deux
  séries appariées ; Clopper-Pearson pour une proportion ; borne de Poisson pour un compte d'événements.
- **Service complet** : cœur réseau GPS + Galileo + BeiDou, GLONASS servi par le VBS+ comme au § 3.2.
  **Service d'origine** : GPS + Galileo, le réglage par défaut.
- Trois exécutions par passage d'épreuve : **A** service complet, nouvelle veille, profils G, GE, GEC, GER ;
  **B** service complet, ancienne veille, mêmes profils ; **C** service d'origine, nouvelle veille, profils G
  et GE.
- Une conclusion n'est retenue que si **les deux rovers d'évaluation s'accordent** ; sinon elle est écrite
  « les rovers ne s'accordent pas », avec les deux chiffres.

## 6. Critères

### 6.1 Outil (banc simulé et essais ; à tenir avant le gel)

| Critère | Énoncé |
|---|---|
| **S0** non-régression | Service d'origine et rovers GE : compteurs identiques, passage par passage, à ceux du binaire de départ (`b3b9bf0d`), pour le premier et le second rover, sur un passage simulé par scénario (maille de 30 km, graine 1) et sur les passages réels du 14 novembre à 04 h |
| **S1** un monde propre ne doit pas punir une constellation de plus | Scénario calme simulé, graines 1 à 3 : pour chaque voie et chaque rover d'évaluation, le taux d'époques fixées des profils GEC et GER est au moins celui du profil GE moins 1 point, et ils n'ont pas plus d'époques de fausse fixation |

Si S1 n'est pas tenu au gel, le défaut est écrit et le profil concerné est mesuré quand même, en le disant.

### 6.2 Épreuve sur le banc simulé (graine 2911, exécutions A et B)

| Critère | Énoncé |
|---|---|
| **S2** règle, passage par passage | Aucune unité (passage, profil GE, GEC ou GER) n'a plus d'époques de fausse fixation du VBS+ avec la nouvelle veille |
| **S3** règle, total | La somme sur ces unités n'est pas plus grande avec la nouvelle veille |

### 6.3 Épreuve sur le réel (Nord et Île-de-France, cinq jours, 140 passages)

| Critère | Énoncé |
|---|---|
| **E1** règle, passage par passage | Exécutions A contre B : aucune unité (passage, profil GE, GEC ou GER) n'a plus d'époques de fausse fixation du VBS+ avec la nouvelle veille. Donné par profil |
| **E2** règle, total | La somme sur ces unités est strictement plus petite avec la nouvelle veille. À côté, sans critère : l'écart en épisodes avec son intervalle, par tranche de distance |
| **E3** fausses alertes | Veille seule sur 24 heures, sans panne, deux jeux de sept bases par réseau (ceux de nord-a, nord-b, idf-a, idf-b), cinq jours : la nouvelle veille fait au plus la moitié des exclusions de l'ancienne, et laisse les bases hors service au plus la moitié du temps. Si l'ancienne veille fait moins de 10 exclusions en tout, le critère est dit « non jugeable » |
| **E4** pannes toujours vues | Saut de 17 cm en plan et dérive en plan de 3 mm/min jusqu'à 6 cm, posés sur la base la plus proche des rovers ; passages nord-a et idf-a, 08 et 20 h, premier et dernier jour d'épreuve (16 passages, exécutions A et B). (a) Aucune unité à deux ou trois constellations n'a plus d'époques de fausse fixation du VBS+ avec la nouvelle veille. (b) Avec la nouvelle veille, la base est écartée à l'époque du saut (2 s au plus) et avant 4 cm de dérive, dans les 16 passages |
| **E5** trois constellations contre deux, sous le même service | Exécution A, voie VBS+, profils GEC et GER contre GE, appariés par station et par passage. (a) Le taux d'époques fixées ne baisse pas de plus de 1 point (borne basse de l'intervalle à 95 % au-dessus de −1 point). (b) Pas d'épisodes de fausse fixation en plus qui soient établis (l'intervalle à 95 % de l'écart ne doit pas être tout entier au-dessus de 0). Les trois autres voies sont mesurées de la même façon et rapportées, sans critère |
| **E6** VBS+ contre VRS, à trois constellations | Exécution A, profils GEC et GER, jusqu'à 50 km : (a) le VBS+ n'a pas plus d'épisodes de fausse fixation que le VRS, par tranche de distance ; (b) son taux d'époques fixées est au moins celui du VRS |
| **E7** le service complet ne nuit pas aux rovers d'aujourd'hui | Exécution A contre C, profil GE, voie VBS+ : le taux d'époques fixées ne baisse pas de plus de 1 point et le total des époques de fausse fixation n'augmente pas |

Sans critère, mais mesuré et rapporté : le profil G (cas toléré) dans toutes les comparaisons ; les quatre
voies par profil et par tranche de distance (époques fixées, époques et épisodes de fausse fixation, avec
intervalles) ; chaque épisode de fausse fixation du VBS+ des profils à trois constellations, listé.

Les mêmes lectures sont faites sur les deux jours de réglage et données à part, comme chiffres de réglage.

*Précision du 30/11/2026, avant le gel (aucun jour d'épreuve téléchargé).* Les jours de réglage ont montré un
fait que le choix des réseaux n'avait pas prévu : **IGNP** (Septentrio PolarX5) est la seule des 22 stations
dont l'horloge n'est pas asservie (environ 0,2 ms d'écart, en dérive, mesuré le 19/11 contre CHE2 et MLVL).
Quand IGNP est une base (passages idf-a et idf-c), le VBS+ livré mélange mal ses mesures avec celles des autres
bases (écart à l'entier du niveau commun : 0,06 à 0,09 cycle au lieu de 0,01) : il fixe beaucoup moins et donne
des fausses fixations au second rover, avec l'ancienne veille comme avec la nouvelle, et sans BeiDou ni GLONASS
aussi. Les voies base seule, VRS et VBS n'en souffrent pas. Ce défaut du VBS+ est hors du sujet de cette mission
(il est écrit dans « Limites connues » et remonté au propriétaire) ; il n'est pas corrigé ici et IGNP reste dans
les réseaux. En conséquence :

- **les critères ne changent pas** : E1 à E7 sont jugés sur tous les passages, comme écrit ;
- chaque lecture est **aussi** donnée à part pour les passages où IGNP est une base (idf-a, idf-c) et pour les
  autres (nord-a à nord-d, idf-b), sans critère de plus ; aucune moyenne ne doit cacher l'un des deux groupes ;
- pour E3 et E4, les jeux de bases idf-a (E3 et E4) portent IGNP : ils sont donnés à part de la même façon.
- **supplément sans critère** : E4 est aussi joué sur le passage idf-b (la panne est alors posée sur MLVL, base à
  horloge asservie), aux mêmes heures et aux mêmes jours, pour savoir si la veille voit les pannes en
  Île-de-France quand la base dérangée n'est pas IGNP. Sur un jour de réglage (19/11, 08 h), la panne posée sur
  IGNP n'a pas été vue à temps, avec l'ancienne veille comme avec la nouvelle : E4 (b) ne devrait donc pas être
  tenu sur idf-a, et ce sera dit.

## 7. Réglage, gel, épreuve

**Ce qui peut être mis au point avant le gel**, sur les jours de réglage et le simulé (graines 1 à 3)
seulement :

- le second rover d'évaluation pour BeiDou et GLONASS (poids, satellites dont les entiers sont cherchés,
  satellites écartés) ; ses réglages pour le GPS et Galileo ne bougent pas ;
- la configuration du premier rover (liste des constellations, poids du code GLONASS) : aucune ligne de son
  code n'est touchée ;
- la façon dont le service sert BeiDou (paire de fréquences, satellites écartés) et dont le VBS+ sert GLONASS
  (distance maximale à la base d'ancrage, marquage des ruptures) ; s'il apparaît au réglage que servir GLONASS
  de cette façon nuit, le VBS+ ne le sert pas et c'est écrit ;
- un contrôle des phases entre stations proches de marques différentes (`vp_banc phases`) pour BeiDou, avant
  de chercher des entiers.

**Avant toute mesure BeiDou** (demande du propriétaire du 29/11/2026) : le correctif du VBS+ du 26/11/2026
(« pas de solution commune sans variance finie ») et la PR `rtk-community/rtkc-hub#39` (éphémérides BeiDou en
fin de semaine BDT), déjà dans `main`, sont vérifiés présents dans le binaire et leurs essais rejoués ; pour
BeiDou, la position des satellites calculée par le banc est contrôlée de part et d'autre d'un changement de
semaine BDT sur un jour de réglage.

*Précision du 29/11/2026, avant toute mesure sur cette base.* Aucun jour de réglage ne franchit un changement de
semaine BDT (il tombe dans la nuit du samedi au dimanche). Le contrôle se fait donc ainsi : le dernier quart
d'heure du samedi 14/11/2026 (jour de la partie 1, déjà sur le poste) et le premier quart d'heure du dimanche
15/11/2026, téléchargé pour ce seul contrôle (deux stations, BRM2 et ENTZ, et les éphémérides du jour). Le 15/11
n'est pas un jour d'épreuve et ne sert à aucun critère. Aucun critère n'est changé.

**Ce qui ne bouge pas** : la veille (les deux valeurs du § 1 sont une décision, pas un réglage de cette
mission), tous les autres réglages livrés, les voies VRS et VBS.

**Gel** : un commit dont le message commence par « gel : », avec le code, les réglages et ce protocole
inchangé. Le binaire de l'épreuve est construit à ce commit ; son empreinte est notée. Les jours d'épreuve sont
téléchargés après ce commit. **L'épreuve est lancée une seule fois.** Un passage qui échoue pour une raison
d'outil (fichier illisible, arrêt du poste) est rejoué tel quel avec le même binaire et c'est dit ; rien
d'autre n'est rejoué.

## 8. Charge du poste

Un seul calcul à la fois, priorité basse, garde de mémoire à 3 Go, disque sous 80 %. L'estimation en heures est
donnée au propriétaire avant tout calcul de plus d'une heure. La taille de l'épreuve du § 6.3 (cinq jours,
quatre heures par jour, trois exécutions) peut être **réduite avant le gel** d'après la durée mesurée sur les
jours de réglage, par une précision datée de ce protocole ; jamais après.

## 9. Ce que ces mesures ne diront pas

- Rien sur le mouvement, le ciel masqué, les récepteurs et antennes bas coût : toutes les stations sont des
  stations géodésiques fixes. C'est sous un ciel masqué qu'une troisième constellation sert le plus à un rover
  réel ; ce cas n'est pas mesuré ici.
- Rien sur ce qu'un récepteur du commerce ferait de GLONASS : les deux rovers d'évaluation ne fixent pas ses
  entiers.
- Rien sur une vraie correction de réseau pour GLONASS : elle n'existe pas dans le dépôt.
- Rien sur le régime B (plus de 50 km, maritime, PPP-RTK) : suivi par d'autres agents.
- Neuf stations, deux régions de plaine, cinq jours d'un même mois : ordre de grandeur, pas une statistique
  nationale. Un jour agité de l'ionosphère n'est pas garanti dans ces jours.
