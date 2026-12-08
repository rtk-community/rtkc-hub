# Mouvement des bases : protocole gelé (hub C)

Décision D7 du propriétaire (16/12/2026, « coder le manque ») : le hub C mesure le mouvement de
chaque base et dit si elle bouge comme ses voisines, ou comme sa plaque tectonique faute de
voisines. Question du propriétaire du 16/12/2026 (« pourquoi le mouvement des plaques et pas la
triangulation ») : la comparaison **principale** est faite aux bases voisines ; la plaque sert quand
la base n'a pas assez de voisines, et pour l'information « comme la plaque ».

Ce protocole est commité **seul**, dans un commit « gel : », **avant toute mesure** (AGENTS.md
§ 4 ter). Les seuils sont fixés sur des raisons physiques et sur la littérature, **sans aucune
donnée réelle** : aucun jour ni aucune base n'a servi à les régler. Toute modification passe par
un nouveau commit « gel : » avant la mesure qu'elle concerne.

## 1. Source

- Table `base_ppp` du hub (migration `0005_ppp_ssr.sql`), remplie par le suivi PPP des bases
  (`src/ppp_db.c`, une ligne toutes les `ppp_log_interval_s`, 60 s par défaut) : position ECEF
  `x, y, z` (m) dans le repère des corrections SSR (une réalisation de l'ITRF).
- Lignes retenues : `x, y, z` présents et finis, rayon géocentrique entre 6 300 et 6 400 km.
- **Jours complets seulement** (jour UTC terminé, avant 00:00 UTC du jour courant) : un point par
  base et par jour UTC = **médiane** de `x`, de `y` et de `z` des lignes du jour (la médiane écarte
  les minutes de convergence après un redémarrage). Un jour compte s'il a **au moins 12 lignes**.
- Profondeur : `base_ppp` est une série purgée à `min(RETENTION_DAYS, plafond)` jours (30 par
  défaut, plafond de 182 jours, décision D1 du 08/12/2026). **Amendement du 16/12/2026 (décision
  du propriétaire : « Oui 120 jours minimum »)** : chaque jour terminé est aussi résumé, avant la
  purge du détail, en **une position par base et par jour UTC** (table `base_position_daily`,
  migration `0160` : médiane de `x`, `y`, `z` et nombre de lignes, **même règle** que ci-dessus :
  rayon, 12 lignes au moins), gardée selon un réglage du back-office de **120 à 3 650 jours,
  1 095 (3 ans) par défaut**. 120 jours est la durée minimale du § 4 : un jour est gardé tant qu'il
  est au plus N jours avant le dernier jour terminé, si bien que N = 120 laisse encore 120 jours
  entre le premier et le dernier point. C'est la seule exception au plafond de 182 jours de D1. Le
  calcul lit les jours résumés, puis les jours de `base_ppp` pas encore résumés, **chaque jour une
  seule fois** ; un jour déjà résumé ne change plus. Ni seuil ni méthode ne changent : sur les
  mêmes positions, le résultat est identique (essai `make essai-positions-bases`).
- Aucune donnée personnelle : position d'une base, déjà connue du hub (table `bases`). Le calcul
  se fait à la lecture (route propre au hub C `GET /api/v1/bases-motion`), gardé en mémoire 1 h
  au plus ; seule la purge horaire écrit les positions journalières.

## 2. Méthode : vitesse d'une base

1. Repère local Est, Nord, Haut au point médian des positions journalières (WGS84/GRS80).
2. Régression linéaire (moindres carrés ordinaires) de l'Est et du Nord sur le temps, en années
   (365,25 jours). Le Haut n'est **pas** utilisé (les modèles de plaque sont horizontaux, le Haut
   est trois fois plus bruité).
3. Valeurs aberrantes : résidus de chaque jour ; un jour est écarté si son résidu Est ou Nord
   dépasse **5 × 1,4826 × MAD** de la composante (MAD : écart absolu médian des résidus ; plancher
   1 mm). On refait la régression, jusqu'à 5 fois ou jusqu'à ce que plus rien ne soit écarté.
4. Incertitude de chaque composante :
   `σ_v = √( (3 · σ_MCO)² + B_rms(T, A)² )`
   - `σ_MCO` : écart-type formel de la pente, tiré de la dispersion des résidus ;
   - **facteur 3** : les erreurs GNSS ne sont pas indépendantes d'un jour à l'autre (bruit de
     scintillement) ; Mao et al. (1999, JGR 104(B2), 2797–2816) trouvent un facteur 5 à 11 sur
     plusieurs années de positions journalières, moins sur des durées courtes ; 3 est retenu pour
     des durées de 4 à 6 mois ;
   - `B_rms(T, A)` : biais de pente que laisse un signal annuel d'amplitude `A` sur une durée `T`,
     en moyenne quadratique sur sa phase inconnue (calcul exact de la pente des moindres carrés
     d'une sinusoïde d'un an sur `[0, T]`) ; Blewitt et Lavallée (2002, JGR 107(B7), 2145) : ce
     biais n'est négligeable qu'au-delà de 2,5 ans (le hub garde 3 ans de positions journalières
     par défaut depuis l'amendement du 16/12/2026 ; le calcul exact de `B_rms` vaut pour toute
     durée et n'est pas changé).
     **A = 2 mm** pour la comparaison à la plaque (amplitude annuelle horizontale courante, 1 à
     2 mm : Dong et al. 2002, JGR 107(B4), 2075) ; **A = 1 mm** pour la comparaison aux voisines
     (la charge hydrologique et atmosphérique, commune sur des centaines de km, s'annule ; il reste
     la part propre au pilier, dilatation thermique).
     Valeurs pour A = 2 mm : 8,0 mm/an sur 120 jours, 6,9 mm/an sur 182 jours.

## 3. Références de comparaison

### 3.1 Bases voisines (comparaison principale)

- Voisine : autre base non archivée, de situation autre que « mobile » (navire), dont la position
  médiane est à **moins de 150 km** (corde entre positions ECEF, même calcul que le choix des
  voisines RTK de `src/rtk_db.c`), et **mesurable** elle-même : durée et nombre de jours du § 4, et
  `3 · σ_MCO ≤ 10 mm/an` sur chaque composante.
- **Au moins 3 voisines** : la médiane de trois résiste à une voisine qui bouge seule.
- Référence : **médiane, composante par composante**, des vitesses horizontales des voisines,
  chacune ramenée dans le repère local de la base (vitesse en ECEF, puis projetée).
- Incertitude de la référence : `σ_ref = 1,2533 · √(moyenne des (3 · σ_MCO,i)²) / √n`
  (efficacité de la médiane).
- Incertitude de la différence : `σ = √( (3 · σ_MCO)² + B_rms(T, 1 mm)² + σ_ref² )`.
- Pourquoi 150 km : les erreurs communes (orbites, horloges, réalisation du repère, charges
  saisonnières) restent fortement corrélées sur des centaines de kilomètres (Wdowinski et al. 1997,
  JGR 102(B8) ; Márquez-Azúa et DeMets 2003, JGR 108(B9)) ; la déformation à l'intérieur d'une
  plaque stable reste sous 1 mm/an sur 150 km. Ce rayon n'est **pas** `rtk_max_km` (60 km par
  défaut), choisi pour fixer les ambiguïtés RTK : trop court pour trouver 3 voisines dans la
  plupart des réseaux.
- Ce que la différence enlève : erreurs communes et mouvement régional. Ce qu'elle repère : une
  base qui bouge seule (glissement, antenne déplacée, pilier ou toit qui travaille, mât penché).

### 3.2 Plaque tectonique (sans assez de voisines, et pour l'information)

- Modèle **ITRF2014-PMM** : Altamimi Z., Métivier L., Rebischung P., Rouby H., Collilieux X.
  (2017), « ITRF2014 plate motion model », *Geophysical Journal International* 209(3), 1906–1912,
  doi:10.1093/gji/ggx136, table 1 (pôles d'Euler, mas/an). Valeurs publiées, pas du code :
  `V = ω × X`, **sans biais de vitesse de l'origine (ORB)** : voir l'amendement du 16/12/2026
  ci-dessous.

  | Plaque | ωx | ωy | ωz |
  |---|---|---|---|
  | ANTA | −0,248 | −0,324 | 0,675 |
  | ARAB | 1,154 | −0,136 | 1,444 |
  | AUST | 1,510 | 1,182 | 1,215 |
  | EURA | −0,085 | −0,531 | 0,770 |
  | INDI | 1,154 | −0,005 | 1,454 |
  | NAZC | −0,333 | −1,544 | 1,623 |
  | NOAM | 0,024 | −0,694 | −0,063 |
  | NUBI | 0,099 | −0,614 | 0,733 |
  | PCFC | −0,409 | 1,047 | −2,169 |
  | SOAM | −0,270 | −0,301 | −0,140 |
  | SOMA | −0,121 | −0,794 | 0,884 |

  **Amendement du 16/12/2026 (gel, avant toute mesure).**
  - **Pas d'ORB.** Le modèle ITRF2014-PMM adopté par l'article n'a pas de biais de vitesse de
    l'origine : « we opted for a model without ORB » (Altamimi et al. 2017, même article). La
    première version de ce protocole donnait ORB = 0,37 ; 0,35 ; 0,74 mm/an : ce sont les valeurs
    d'**ITRF2008-PMM** (Altamimi et al. 2012), recopiées par erreur. Elles sont retirées : la
    vitesse de plaque est `V = ω × X`. Erreur relevée par la relecture du tableau 1 de l'article
    (GJI 209(3) 1906, academic.oup.com) faite le 16/12/2026 ; les 11 pôles ci-dessus y sont exacts.
    L'effet du retrait sur la vitesse prédite est au plus de √(0,37² + 0,35² + 0,74²) ≈ 0,9 mm/an.
  - **Repère des positions.** Les positions de `base_ppp` viennent du PPP du hub avec des produits
    de l'IGS : elles sont **probablement** dans IGS20, réalisation GNSS d'ITRF2020, alors que le
    modèle de plaques est celui d'ITRF2014. Ordre de grandeur attendu de l'écart de vitesse : les
    paramètres de passage ITRF2020 → ITRF2014 publiés par l'IGN ont des taux de translation de
    l'ordre de 0,1 à 0,2 mm/an par axe, sans taux de rotation ni d'échelle notables ; s'y ajoutent
    les différences entre les pôles des deux modèles (ITRF2014-PMM et ITRF2020-PMM), de quelques
    dixièmes de mm/an aux intérieurs stables. Total attendu : **moins de 0,5 mm/an**, couvert par
    l'incertitude du modèle de 1 mm/an (§ 4), qui reste **inchangée**. Ces valeurs sont citées de
    mémoire comme ordre de grandeur, pas mesurées, et rien n'est réglé sur des données ; aucun seuil
    ne change. Le repère réel des positions PPP du hub n'a pas été vérifié.
- Plaque d'une base : par son **pays** (fonds de carte du hub, `geo/monde.json`), d'après une
  table fermée de pays situés à l'intérieur stable d'une seule plaque (`src/mouvement.c`). Un pays
  traversé par une limite de plaques ou en zone déformée (États-Unis, Italie, Grèce, Turquie,
  Islande, Japon, Nouvelle-Zélande, Indonésie, Chili…) n'a **pas** de plaque : « non mesuré par
  la plaque ». Pas de comparaison par point le long des limites (aucune donnée de limites dans le
  hub).
- Incertitude du modèle : **1 mm/an** par composante (déformation intraplaque et rebond
  postglaciaire horizontal ; résidus de l'ITRF2014-PMM sous 0,5 mm/an).
- Incertitude de la différence : `σ = √( (3 · σ_MCO)² + B_rms(T, 2 mm)² + 1² )`.

## 4. Seuils (gelés)

| Seuil | Valeur | Raison physique |
|---|---|---|
| Lignes par jour | ≥ 12 | une médiane journalière sur moins de 12 solutions ne vaut pas un jour |
| Durée mesurée `T` (premier au dernier jour gardé) | **≥ 120 jours** | à 2,5 cm/an la plaque déplace la base de 8 mm en 120 jours, au-dessus du bruit d'une médiane journalière (quelques mm) ; en dessous, le biais saisonnier (`B_rms` ≥ 8 mm/an) écrase tout |
| Jours gardés | **≥ 60** | la moitié des jours d'une durée minimale : une base souvent coupée n'a pas une pente fiable |
| Voisines | **≥ 3 à moins de 150 km** | § 3.1 |
| « Bouge autrement » | écart horizontal `Δ > 3 σ` **et** `Δ > 5 mm/an` | 3 σ : 1,1 % de fausses alertes pour un écart nul (loi de Rayleigh, `exp(−9/2)`) ; 5 mm/an : en dessous, déformation intraplaque, rebond postglaciaire et erreur du modèle se confondent |
| Trop imprécis | `σ > 10 mm/an` sans « bouge autrement » | au-delà, le test ne verrait qu'un écart de plus de 3 cm/an : dire « comme la plaque » serait trompeur |

`σ` est la moyenne quadratique des incertitudes des deux composantes de la différence
(`√((σ_E² + σ_N²)/2)`).

## 5. Résultat d'une base

- `comme` : la base bouge comme ses voisines (« comparée à N voisines ») ou comme la plaque
  (« comparée à la plaque »).
- `autrement` : « bouge autrement », en nommant la comparaison qui le déclenche.
- `non_mesure`, avec la raison :
  - `mobile` : situation « mobile » (navire) ; compté à part, comme la maquette ;
  - `aucune_position` : aucune ligne utilisable ;
  - `historique_court` : `T` < 120 jours (avec `T` et la conservation des positions journalières
    réglée) ;
  - `trop_peu_de_jours` : moins de 60 jours gardés ;
  - `dates_egales` : tous les points à la même date (pente indéfinie) ;
  - `sans_reference` : moins de 3 voisines mesurables et pas de plaque connue ;
  - `imprecis` : § 4.
- Choix de la comparaison : voisines si au moins 3 voisines mesurables, sinon plaque. Quand la
  plaque est connue, son verdict est aussi rendu, pour l'information « comme la plaque ».
- Vitesse affichée : norme de la vitesse horizontale mesurée (cm/an, une décimale) ; pour une base
  qui bouge autrement, l'écart `Δ` est affiché.
- Tri « Mouvement, le plus fort d'abord » : écart `Δ` décroissant ; les bases non mesurées à la fin.

## 6. Essais (synthétiques, pas des mesures au sens du § 4 ter)

Bases synthétiques de vitesse connue sur plusieurs plaques (EURA, NOAM, AUST, PCFC, NUBI), bruit
blanc pseudo-aléatoire de graine fixe ; cas limites : pas assez de points, durée courte, dates
égales, valeurs aberrantes, voisines insuffisantes, base mobile, valeurs non finies (fuzz). Ces
essais vérifient le calcul, pas les seuils.

## 7. Ce qui n'est pas fait

- **Aucun essai sur données réelles.** Une épreuve sur données réelles demandera, avant d'être
  lancée, un commit « gel : » qui nomme des bases et des jours jamais vus (par exemple des
  solutions journalières publiques de stations EPN), avec ces seuils inchangés, lancée une seule
  fois, et fausses alertes comptées par épisode avec intervalle de confiance.
- Les sauts (antenne déplacée d'un coup) ne sont pas modélisés : ils gonflent la dispersion ou
  sont écartés comme aberrants ; la surveillance RTK du hub (« mouvement brusque de l'antenne »,
  `src/rtk.c`) les signale déjà.
- Le Haut (affaissement, soulèvement) n'est pas comparé.
- Les valeurs de la table 1 ont été saisies sans accès réseau pendant ce chantier, puis relues
  contre l'article le 16/12/2026 : les 11 pôles sont exacts, l'ORB était faux et a été retiré
  (amendement du § 3.2).
- Le repère des positions PPP (IGS20 probable) n'est pas vérifié ; l'écart attendu avec
  ITRF2014-PMM est estimé, pas mesuré (§ 3.2).
