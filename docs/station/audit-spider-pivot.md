# Station et Hub face à Leica GNSS Spider et Trimble Pivot (6/11/2026)

Demande du propriétaire (6/11, 8 h 30) : « rattraper ton retard sur Station et Hub, niveau égal à
supérieur à Leica Spider et Trimble Pivot ».

Sources : pages produit de Leica (GNSS Spider, SpiderQC, serveurs GR30/GR50 et leur logiciel
RefWorx) et de Trimble (Pivot Platform, Integrity Manager), lues le 6/11 ; liens en fin de page.
Spider et Pivot sont des logiciels de **réseau** (dizaines à centaines de stations, serveur
central). RTK Community répartit ces fonctions entre la **Station** (sur chaque base, comme le
logiciel embarqué d'un récepteur de référence) et le **Hub** (le centre du réseau).

## 1. Tableau de comparaison

| Fonction (Spider / Pivot) | Où chez RTK Community | État au 6/11 au soir |
| --- | --- | --- |
| Flux entrants et sortants (Pivot « Streaming Manager »), NTRIP caster, serveur et client | Station : sorties vers 1 à n casters, caster local, TCP, série, relais NTRIP en entrée ; Hub : caster | fait |
| **Graphiques des flux** : messages par type, satellites, SNR, latence | Station, onglet **Flux** (1 h, 6 h, 24 h, C/N0 selon l'élévation) ; Hub : vue du ciel, SNR/élévation, suite des messages (`sky.rs`) | **fait le 6/11** (Station) |
| Contrôle qualité des données (SpiderQC : suivi, coupures, glissements de cycle, multitrajet, SNR) | Station : **rapport de qualité** (disponibilité, coupures > 30 s, latence médiane et 95 %, satellites, C/N0) et **qualité du signal** par fenêtre de 15 min (multitrajet de code par bande, sauts de cycle pour 1 000, complétude, verdict selon les seuils IGS) ; Hub : score de santé du flux et le même contrôle du signal par base (`gnss_engine::sigqc`) | **fait le 6/11** (Station) ; **conformité des fichiers RINEX** et rapport par satellite : fait le 6/11 (Enregistrements › Contrôler) |
| Configuration centrale des récepteurs, mises à jour du firmware à distance (Pivot « Instrument Configurator », Spider) | Station : profils u-blox, Septentrio, Unicore (prévisualisés, appliqués sur confirmation) ; firmware Septentrio et Unicore sur ordre du hub (contrat 18) ou depuis la page ; **interface web du mosaic-X5** à travers la station | **relais vers l'interface web fait le 6/11** |
| Surveillance des paramètres de l'instrument (tension, stockage) et messages | Station : machine (disque, mémoire, température, horloge, sous-tension), flux, alertes ntfy, webhook, Telegram ; agents internes ; **état publié par le récepteur** (antenne, température, surcharge, brouillage : Septentrio `ReceiverStatus`, u-blox `MON-RF`) | **fait le 6/11** ; la tension d'alimentation n'est publiée par aucun de nos modules : surveillée côté micro-ordinateur |
| Intégrité des stations : mouvement d'antenne (Pivot « Integrity Manager » : moteur réseau, RTK serveur, post-traitement ; SpiderQC) | Hub : lignes de base RTK avec les voisines et ajustement réseau (qui a bougé), PPP temps réel, surveillance automatique (rétrogradation, quarantaine) | fait |
| **Mouvement rapide** (Pivot « Rapid Motion Engine », 3 cm/s chaque seconde ; Leica VADASE) | Station : **contrôle de position** (ligne de base RTK chaque seconde, mouvement brusque de plus de 3 cm confirmé sur 3 s en alerte critique) | **fait le 6/11** (Station et hub : chaque liaison RTK base ← voisine, coupable désigné par les liaisons) |
| Position absolue et intégrité des coordonnées (Pivot RTX, Leica CrossCheck) | Hub : PPP (temps réel et différé), levé de 24 h, adoption d'une référence, correction proposée à la station | fait |
| **Contrôle du pilier par la base elle-même** (Leica « Site Monitor » : la base calcule sa position RTK depuis une voisine tout en restant base) | Station : `[pipeline.monitor]`, référence = base voisine reçue en NTRIP (« Ajouter une base voisine ») ou second récepteur du site ; écart médian sur 10 min, alertes ; Hub (centralisé) | **fait le 6/11** |
| Plusieurs récepteurs, secours (Spider : redondance) | Station : secours, complément de constellations, choix du récepteur par caster, modèles | **fait le 6/11** |
| Enregistrement RINEX multi-sessions, FTP | Station : RINEX natif 3.04, 3.05, 4.02, plusieurs enregistrements par chaîne, envoi rclone ; Hub : archive RTCM → RINEX | fait |
| Gestion des RINEX pour les utilisateurs (concaténation, décimation, téléchargement en ligne : SpiderWeb) | Hub : RINEX pour le post-traitement des rovers (PPK) | **fait le 6/11** : portail du back-office (Données RINEX, 24 h, décimation, systèmes, reçu et conformité) ; travaux RINEX des rovers |
| Carte de l'état du réseau (Pivot avec Google Maps) | Hub : carte Leaflet / OpenStreetMap | fait |
| Gestion des accès aux corrections, abonnements, comptabilité (Spider Business Center) | Hub : comptes, rôles, double authentification, suivi des rovers et de leur usage | partiel : **abonnements et comptabilité** hors objet pour un réseau associatif |
| Cartes d'erreur résiduelle pour les utilisateurs (SpiderQC « NOVA maps ») | Hub : VBS, atmosphère régionale | **fait le 6/11** : carte de couverture colorée par précision attendue (8 mm + 1 ppm depuis la base la plus proche) ; pas encore de résidus mesurés |
| Réseau RTK (VRS, MAX, i-MAX), biais de code, coordonnées dynamiques | Hub : VBS (avec `vbsd` de Centipède), L2C préféré pour les UM980 | fait pour le VBS ; reste propre à Centipède |
| Mises à jour du logiciel de station | Station : par le hub (A/B, signature, retour arrière) et **depuis la page** (« Installer une mise à jour ») | **fait le 6/11** |
| Tout dans un navigateur, en français et en anglais, logiciel libre | Station et Hub | fait (Spider et Pivot sont propriétaires et payants) |

## 2. Ce qui nous place au-dessus

- **Coût et liberté** : logiciel libre, Raspberry Pi, récepteurs de 300 à 600 €.
- **Agents internes** (diagnostic expliqué en clair, sans IA externe payante), en corrélation avec
  le hub (modes communs à plusieurs bases).
- **Plug and play** des récepteurs (branchés à chaud ou à froid, reconnus tout seuls).
- **Complément de constellations** en temps réel entre deux récepteurs d'une même antenne, et
  modèles prêts (base SSR, correction en temps réel, site de référence).
- **ADVNULLANTENNA par caster** : la même base sert Centipède et un service absolu.

## 3. Ce qui reste, par ordre de valeur pour le réseau

1. ~~Mouvement rapide sur le hub~~ : fait le 6/11, même règle que la Station
   (`gnss_engine::motion`), sur chaque liaison RTK du hub.
2. ~~Ligne de base mixte u-blox / Septentrio~~ : réglé le 6/11.
   - **Cause.** La divergence venait du simulateur, pas du moteur. Chaque doublure tirait ses
     orbites et ses biais satellites selon ses propres signaux : Galileo, GLONASS et BeiDou
     différaient d'un u-blox simulé à un Septentrio simulé. Toutes les doublures simulent
     maintenant les mêmes signaux et retirent en sortie ceux de leur récepteur.
   - **Vérifié.** L'essai direct du moteur avec les deux codecs (UBX et SBF encodés puis relus)
     donne les quatre combinaisons au millimètre l'une de l'autre, en statique comme en
     cinématique. De bout en bout, le contrôle de position de la Station tourne sur une ligne de
     base mixte de 2,2 km, fixée : a à 1 ou 2 mm en plan et à 4 mm en hauteur, médiane sur 90 s.
   - **Une fausse piste écartée.** L'écart de 2 cm en hauteur vu d'abord se retrouvait aussi en
     u-blox / u-blox selon l'heure (la géométrie). Il venait de la fenêtre de 40 s de l'essai,
     trop courte pour des solutions cinématiques ; elle passe à 90 s.
   - **À confirmer** sur des enregistrements réels d'un UM982 et d'un mosaic-X5.
3. ~~Conformité des fichiers RINEX~~ : fait le 6/11 (`gnss_engine::rinexqc`). L'écriture ajoute
   les enregistrements qui manquaient (`SYS / PHASE SHIFT` et `GLONASS COD/PHS/BIS` en 3.0x,
   `SIGNAL STRENGTH UNIT`, `LEAP SECONDS`, canaux GLONASS tirés des MSM). La Station contrôle
   chaque fichier sur demande et fait un rapport par satellite.
4. ~~Portail RINEX du hub~~ : fait le 6/11. Détail de la base › Données RINEX : 24 h au plus,
   concaténées depuis l'archive horaire, décimées, systèmes choisis, reçu et conformité.
5. ~~Carte de précision attendue~~ : fait le 6/11 (VBS › Couverture › Couleurs : précision
   attendue, modèle 8 mm + 1 ppm). Reste à la nourrir de résidus mesurés (lignes de base du réseau,
   sondes), comme les cartes NOVA de SpiderQC.
6. ~~Tension d'alimentation des récepteurs~~ : traité le 6/11, autrement que prévu.
   - **Ce qui est publié.** Aucun de nos récepteurs ne publie sa tension d'alimentation. Les
     modules (mosaic-X5, ZED-F9P, UM982) sont alimentés en 3,3 V régulé par leur carte et ne
     mesurent pas l'entrée. La tension se surveille donc côté micro-ordinateur : sous-tension du
     Pi, page Système, alertes `power:*`.
   - **Ce que la Station lit maintenant** (`gnss_engine::rxhealth`), sur le port du récepteur :
     - Septentrio `ReceiverStatus` (SBF 4014) : température, charge et surcharge du processeur,
       défaut d'antenne (surintensité), courant tiré par l'antenne ;
     - u-blox `UBX-MON-RF` : état de l'antenne par bande (OK, court-circuit, circuit ouvert,
       non alimentée) et brouillage.
   - **Alertes `rx:<chaîne>:*`** :
     - antenne en court-circuit ou en circuit ouvert, critique ;
     - antenne qui ne tire plus de courant alors qu'elle en tirait, critique. Le port sans courant
       continu d'un séparateur n'alerte pas ;
     - récepteur à 75 °C, avertissement ; à 85 °C, critique ;
     - surcharge du récepteur et brouillage critique, avertissement.
   - **Affichage.** Lignes « Antenne (selon le récepteur) » et « Température du récepteur » de
     l'onglet État. Remontée au hub dans la télémétrie : constats `receiver_antenna_fault`,
     `receiver_hot` et `receiver_cpu_overload`.
   - **À activer sur le récepteur** (sur place, avec le propriétaire) :
     - u-blox : le profil « sortie brute » de la Station règle `MON-RF` toutes les 10 s
       (`CFG-MSGOUT-UBX_MON_RF_<port>`, clé UART1 `0x2091035A`, relevée dans la table des clés de
       pyubx2) ;
     - Septentrio : le profil RTCM de la Station ouvre le port au SBF à côté du RTCM et y met
       `ReceiverStatus` toutes les 10 s (`setSBFOutput, Stream10, <port>, ReceiverStatus, sec10`).
       Syntaxe relevée dans le guide d'intégration Septentrio de MicroStrain, nom du bloc dans
       celui de GPSPatron. Elle est à confirmer au premier envoi : le récepteur accuse chaque
       commande et l'envoi s'arrête au premier refus. En sortie SBF brute (comme RTKBase),
       ajouter `ReceiverStatus` au flux SBF à la main ;
     - Unicore : rien de documenté trouvé.

## Sources

- [Leica GNSS Spider](https://leica-geosystems.com/en-gb/products/gnss-reference-networks/software/leica-gnss-spider)
- [Leica SpiderQC](https://leica-geosystems.com/products/gnss-systems/software/leica-spiderqc)
- [Leica GR50 et GR30 (RefWorx, Site Monitor, VADASE)](https://dr.leica-geosystems.com/da/products/gnss-reference-networks/receivers/leica-gr50-and-gr30)
- [Trimble Pivot Platform](https://geospatial.trimble.com/en/products/software/trimble-pivot-platform)
- [Trimble Integrity Manager (moteurs de mouvement)](https://amerisurv.com/2007/07/09/trimble-integrity-manager-monitors-gnss-infrastructure-network-dynamics/)
