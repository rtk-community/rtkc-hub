# Solutions journalières : la piste vers le millimètre

But : pour chaque base suivie, une coordonnée de référence **millimétrique et vérifiée chaque
jour**, la détection automatique des supports qui bougent (antenne changée, choc, mât qui
s'incline) et des séries temporelles exploitables. C'est ce que fait EUREF pour ses stations ;
aucun réseau amateur ne le fait.

Proposition (feuille de route § 4) précisée le 3/11, avec ce qui existe déjà dans le hub.

## Ce qui existe

| Brique | État |
| --- | --- |
| Archive RTCM horaire de chaque base locale (écrite par `gnss-qc`), conversion en RINEX 3.04 | en service |
| Levé absolu (`abs_surveys`) : PPP statique 24 h, produits finaux (CODE, IGS) sinon rapides, recalcul aux finaux, résultat en ITRF2020 et ETRF2000, à l'ARP, au centre de phase L1 et au repère | en service |
| Fixation des ambiguïtés validée (taux de réussite, cohérence, identification, résidus, refus motivé) | 3/11 |
| Chaîne des repères et des points (ITRF2020 ↔ ETRF2000, ARP ↔ centre de phase L1 ADVNULLANTENNA) | 3/11 |
| Lignes de base temps réel entre voisines, ajustement réseau (éphémérides radiodiffusées) | en service |
| `gnss_engine::series` : vitesse robuste, sauts (segmentation binaire), jours aberrants | 3/11, premier jet |

## Chaîne proposée

Chaque nuit pour le jour J (puis de nouveau à J + 14 avec les produits finaux) :

1. **PPP journalier** de chaque base qui a au moins 20 h d'archive pour J : le levé absolu, lancé
   sur l'archive horaire (pas d'enregistrement dédié). Sortie : ITRF2020 au milieu du jour,
   covariance, taux de fixation, refus de fixation par cause.
2. **Lignes de base journalières** entre bases voisines (≤ 50 km) et vers les stations RGP les plus
   proches (fichiers RINEX publics de l'IGN à 30 s), 24 h, orbites finales, ambiguïtés fixées.
3. **Ajustement réseau du jour** à contraintes minimales sur les stations RGP (coordonnées
   RGF93 v2b publiées) : coordonnées RGF93 v2b de chaque base pour J, avec covariance. Contrôle
   croisé PPP / réseau (écart rapporté à sa covariance) : une base où les deux divergent est
   signalée, pas moyennée.
4. **Série temporelle** par base (`series::analyse`) : vitesse, sauts, jours aberrants ; alertes
   « saut de X mm le jour J » et « vitesse anormale ».
5. **Référence proposée**, jamais adoptée automatiquement : niveau du dernier segment de la série,
   avec son écart à la référence actuelle ; l'opérateur l'adopte (point et repère enregistrés).

## Leviers du millimètre, par ordre d'effet

1. **Antennes** : type IGS exact et radôme, calibrations individuelles (PCV) quand elles existent,
   point de référence explicite (fait le 3/11 pour l'ARP et le centre de phase L1).
2. **Troposphère** : gradients horizontaux, fonction de projection VMF3 (ou GPT3 sans données),
   ZWD horaire.
3. **Surcharges** : marée océanique (coefficients FES2014b par site), marée polaire ; surcharge
   atmosphérique en option.
4. **Multitrajet** : masque à 10°, pondération par élévation et C/N0, filtrage sidéral sur les
   résidus des jours précédents.
5. **Ambiguïtés en réseau** (doubles différences sur 24 h) plutôt que le PPP seul.
6. **Repère** : vitesses intra-plaques résiduelles de l'ETRF2000 (≲ 1 mm/an en France) pour
   ramener exactement à RGF93 v2b (époque 2019.0) ; aujourd'hui négligées.
7. **Bruit coloré** des séries (scintillation) : incertitudes de vitesse réalistes (maximum de
   vraisemblance) ; le premier jet suppose un bruit blanc, donc des écarts-types optimistes.
8. Ionosphère différentielle des lignes de base en Gauss–Markov (constat de la revue des fixations).

## Données nécessaires

- Produits IGS/CODE finaux et rapides : déjà téléchargés par le levé absolu.
- RINEX journaliers RGP et coordonnées RGF93 v2b de leurs stations : à télécharger depuis l'IGN
  par le serveur d'essai (le bac à sable de développement n'y a pas accès).
- ANTEX `igs20.atx` : déjà utilisé.

## Stockage et interface (à faire)

- `base_daily` : base, jour, source (`ppp`, `réseau`), produits, ITRF2020, ETRF2000, écart
  E/N/U à la référence, écarts-types, époques, taux de fixation, refus de fixation, statut.
- `base_series` : base, mise à jour, vitesse et écart-type, sauts, jours aberrants, niveau actuel.
- Fiche de la base : graphe E/N/U journalier avec barres d'erreur, sauts marqués ; alerte
  `series:step:<base>`.

## Charge

PPP 24 h à 30 s : 2 880 époques, quelques secondes par base ; une cinquantaine de bases tient en
quelques minutes par nuit sur le Pi. Les lignes de base journalières coûtent autant par paire.

## Prochaines étapes

1. Ordonnanceur nocturne dans `gnss-ppp live` : un levé par base et par jour depuis l'archive
   horaire, reprise aux finaux ; tables, API et graphe (Opus xhigh).
2. Lignes de base 24 h avec les stations RGP et ajustement à contraintes minimales (Opus max ou
   Fable).
3. Surcharges océaniques, gradients troposphériques, bruit coloré (Opus xhigh).
