# Calcul partagé et mesure continue : note de conception

Note du 08/12/2026. **Documentation seulement : aucune ligne de code, rien n'est allumé, rien n'est
essayé.** Les faits du § 2 sont relevés dans les documents du dépôt à cette date (chemins cités) ;
ils n'ont pas été revérifiés dans le code, sauf la règle de purge du hub (§ 4.1 bis). Les seuils du plan
(§ 6) sont tous **à fixer après la première mesure**, puis gelés avant chaque épreuve (`AGENTS.md`
§ 4 ter). Les valeurs du § 8 sont des propositions.

Décisions du propriétaire du 08/12/2026, reprises dans cette note : la mesure d'abord ; le socle
dans un programme C à part, sur 127.0.0.1, éteint par défaut et piloté par le back-office ; six
mois de conservation, purge à borne stricte, avec la même définition que le hub ; les positions des
rovers gardent leur propre règle.

Sens des mots, fixé par le propriétaire le 08/12/2026 :

- **calcul partagé** : un **socle commun**. Ce que le contrôle qualité, la veille des bases, le cœur
  réseau du VBS+ et l'état PPP-RTK calculent aujourd'hui chacun de leur côté est calculé **une seule
  fois par époque**, et toutes les fonctions (donc tous les rovers) s'en servent ;
- **mesure continue** : mesurer **en permanence** la **qualité** de ce qui est servi aux rovers et le
  **coût** du calcul, au lieu de mesures faites une fois au banc.

## 1. Le besoin

Aujourd'hui plusieurs fonctions lisent les mêmes bases et refont chacune les mêmes calculs, et ce
que valent ces calculs n'est connu que par des campagnes au banc, datées et simulées. Il faut un
calcul fait une fois et partagé, et une mesure permanente de sa qualité et de son coût, pour savoir
à tout moment si le service est bon et ce qu'il coûte.

## 2. Ce qui existe aujourd'hui

Rappel général : il n'y a pas de hub en service réel (serveur non loué, Raspberry Pi d'essai non
déployé : `docs/station/banc-54-ssr.md`, `docs/pistes-2027.md` § 1). « Banc » veut dire : essayé sur
le PC, en simulation ou en rejeu.

### 2.1 Calculs

| Élément | Où | En service ? |
| --- | --- | --- |
| Contrôle qualité des bases (une fenêtre toutes les 10 s, note de 0 à 100, alertes `qc:*`) | hub : `gnss-qc` (Rust), `mh-qc` (hub C) ; `docs/exploitation.md` | code livré ; banc seulement |
| Vue du ciel et signaux (`stream_sky`, une ligne par minute) | hub ; `docs/exploitation.md` § « Ciel et signaux » | code livré ; banc seulement |
| Qualité du flux vue par la Station (24 h et 15 min : multitrajet, sauts de cycle) | Station, onglet Flux ; `docs/manuel/fr/manuel.md` § 14 | livré avec la Station ; **calcul séparé** de celui du hub |
| Contrôle de position d'une base | Station (ligne de base locale) **et** hub (contrôle par les voisines, ajustement réseau, PPP) **et** surveillance automatique | livré ; **calculé à trois endroits** |
| Veille d'intégrité des bases (`vp_veille`) : rend des mesures « propres » | `c_port/vbs-plus/` ; `docs/vbs-plus/resultats.md` § 2.2 | banc C seulement |
| Cœur réseau (liaisons, entiers, fermetures), déjà « une fois pour tout le réseau » | `ge_netrtk` ; `docs/vbs/vbs-rtkc.md` § 3.7, `docs/rtk-reseau.md` § 7 ter | banc en C ; service continu en Rust seulement (`gnss-vrs`) |
| État PPP-RTK régional (`pr_etat`, `pr_modele`), « une fois par époque pour toute la région » | `docs/ppp-rtk/resultats.md` § 1 à 3, `docs/ppp-rtk/conception-rovers-eloignes.md` § 8 | banc ; livré éteint (`etat_mode` = 0) ; programme producteur prévu, **pas écrit** |
| Atmosphère régionale (un plan toutes les 30 s) | hub Rust `atmo.rs`, table `base_atmo` | partiel, éteint par défaut |
| Station virtuelle, session et sortie RTCM | VBS+ (`vp_session`, `vp_sortie`) | banc ; **refait pour chaque rover**, et doit le rester |
| Partages déjà faits : un seul abonnement par flux, éphémérides communes, archive décodée une fois | hub Rust ; `docs/exploitation.md` | livré |
| Aiguillage des rovers (NEAR ; `vbs_min_km` / `vbs_max_km` ; `ppp_rtk_mountpoints`) | caster C (dépôt `caster`) | NEAR en service ; les deux autres éteints |

### 2.2 Mesures

| Élément | Où | En service ? |
| --- | --- | --- |
| Campagnes VBS+, PPP-RTK, intégrité du rover | `docs/vbs-plus/resultats.md` § 10 et 11, `docs/ppp-rtk/resultats.md` § 6, `docs/rover-integrite/resultats.md` | **ponctuelles**, datées, simulées |
| Journal des métriques du VBS+ (un `bilan` par rover toutes les 60 s) | `docs/vbs-plus/telemetrie.md` § 2 | banc ; le hub ne le lit pas |
| Fichier d'état du moteur réseau (toutes les 10 s : fermeture, témoin, rejets, `taux_fix`) | contrat 22, `docs/vbs-plus/telemetrie.md` § 3 | Rust : oui ; champs `vbs_plus` : proposition, pas dans le contrat |
| Coût du calcul (`charge.cpu_ms_par_s`, `charge.memoire_mio`) | contrat 22 | rempli par `gnss-vrs` ; **vide** (`null`) côté VBS+ |
| Station témoin (une vraie base hors du réseau, contrôlée comme un rover) | `gv_temoin` ; `docs/vbs-plus/resultats.md` § 10.5 | livrée ; ne joue que si une base libre est à 5 km au plus |
| Métriques au format Prometheus | caster, contrôle qualité du hub ; `docs/outils-retenus-hub.md` | exposées ; rien ne les garde ni ne les affiche (VictoriaMetrics et Grafana « à ajouter ») |
| Endurance du hub et de la station d'essai (relevés chaque minute, rapports jour, semaine, 30 jours) | `docs/validation/endurance.md`, `endurance-54.md`, `format-endurance.md` | kits écrits ; **pas installés** ; aucun résultat |
| Conservation | `RETENTION_DAYS` (30 jours, fichier `.env`) ; `QC_DETAIL_DAYS` (hub C seulement, éteint) ; `docs/exploitation/conservation-controle-qualite.md` | hors back-office |
| Conservation « 6 mois » = 182 jours, borne stricte | caster : `log_retention_days`, `history_retention_days`, `clickhouse_ttl_days` (dépôt `caster`, `docs/contrats/journaux.md` § 6.1) ; hub C : onglet Caster › Conservation des données | caster : livré ; onglet du hub C : PR #96, en brouillon |
| Indice de confiance par base, recalculé en continu | `docs/pistes-2027.md` § 1 et § 7 | pas commencé |
| Compteur commun des trous (contrôle qualité, relais, PPP, SSR) | `docs/validation/endurance.md` § « Sondes de reprise » | n'existe pas |

## 3. Ce qu'on ne sait pas

1. **Combien on gagnerait à partager.** Le coût du cœur réseau est mesuré au banc (1,4 à 1,8 ms par
   époque) ; celui de l'état PPP-RTK est **supposé** ; celui du contrôle qualité et de la veille,
   pris ensemble sur les mêmes bases, n'est écrit nulle part. Aucun chiffre sur Raspberry Pi 5.
2. **Si les calculs « en double » donnent vraiment le même résultat.** La qualité du flux de la
   Station et celle du hub, ou les trois contrôles de position, n'ont pas été comparés entre eux.
3. **Ce que vaut le service sur des données réelles et dans la durée.** Tous les résultats sont
   simulés ; aucun service C ne tourne en continu ; le retard d'envoi n'est pas mesuré.
4. **Ce que voit une station témoin.** Elle couvrirait 2,4 à 4,6 % des zones, voit mal une dérive
   lente, et ses seuils n'ont pas été remesurés (`docs/vbs-plus/resultats.md` § 3.4 bis et § 5.7).
5. **Ce que coûte la mesure elle-même** (temps, mémoire, place sur disque sur six mois), et la durée
   d'une purge sur une vraie base de plusieurs mois (déjà noté non mesuré pour le contrôle qualité).
6. **Comment se comporte chaque fonction quand le socle se tait ou se trompe.**
7. Ce que les champs `vbs_plus` deviendront dans le contrat 22 : ajout pas encore validé.

## 4. Le principe proposé

**Mesurer d'abord, partager ensuite.** Sans mesure de départ, on ne peut pas prouver que partager
fait gagner quelque chose, ni que cela ne dégrade rien.

### 4.1 La mesure continue

Un **relevé par minute**, écrit par un programme à part qui ne fait que **lire** ce qui existe déjà
(fichier d'état du contrat 22, métriques Prometheus, journal des métriques). Il ne sert rien aux
rovers et ne modifie aucun programme en place.

- **Qualité** : écart de la station témoin, accord des entiers (fermeture), signaux et bases
  écartés, part des époques fixées annoncées par les rovers, incertitude d'interpolation, note du
  contrôle qualité, âge de ce qui est servi, trous.
- **Coût** : temps de calcul par époque, mémoire, octets par seconde, retard d'envoi.
- **Forme** : le format commun de l'endurance (`docs/validation/format-endurance.md`), avec ses
  trois rapports : jour, semaine, 30 jours glissants. Une donnée absente reste absente.
- **Aucune donnée personnelle** : ni adresse ni position de rover ; une session est un jeton opaque.
- **Conservation** : le détail quelques jours, puis un résumé par heure, **six mois au plus**,
  selon la règle du § 4.1 bis. Les positions des rovers ne sont pas concernées : elles gardent leur
  règle (RGPD par défaut, `AGENTS.md` § 5).

### 4.1 bis La borne de conservation : la même définition que le hub

- **« 6 mois » vaut 182 jours**, réglés en jours. C'est la valeur du projet partout : réglages de
  conservation du caster (`log_retention_days`, `history_retention_days`, `clickhouse_ttl_days`, 182
  par défaut ; contrat `docs/contrats/journaux.md` § 6.1 du dépôt `caster`) et onglet **Caster ›
  Conservation des données** du hub C (PR #96, encore en brouillon : 182 jours par défaut).
- **Borne stricte** (décision du propriétaire du 05/12/2026, même contrat § 6.1) : **aucune mesure
  ne vit plus longtemps que la valeur réglée**. Avec 182, aucun relevé de plus de 182 jours n'existe,
  à aucun moment, programme en marche. La purge ne peut donc pas attendre qu'un relevé ait dépassé
  la borne : elle efface ce qui la dépasserait avant son passage suivant.
- **La purge** est celle que le hub lance déjà **toutes les heures** ; l'âge se compte depuis
  l'heure du relevé, donnée par la base de données. Avec une purge horaire, un relevé part donc
  entre 181 jours 23 heures et 182 jours.
- **Limites, les mêmes que pour le caster** : un programme arrêté n'efface rien avant son
  redémarrage ; les sauvegardes et les copies envoyées ailleurs ne sont pas purgées par lui.

**Écart à signaler, vu dans le code du hub** (`crates/hub/src/db.rs`, fonction `purge`) : la purge
générale du hub (`RETENTION_DAYS`) efface chaque heure ce qui est **plus vieux** que la durée
réglée. Une ligne peut donc y vivre jusqu'à une heure de plus que la valeur : cette purge-là n'est
pas à borne stricte. Cette note ne la change pas ; la mesure continue, elle, suit la borne stricte.

### 4.2 Le calcul partagé (socle commun)

Une fois par époque, pour toutes les bases, dans cet ordre :

1. lecture et décodage des mesures de chaque base (une seule fois) ;
2. veille d'intégrité : mesures « propres », signaux et bases écartés ;
3. éphémérides communes ;
4. cœur réseau : liaisons, entiers, fermetures ;
5. état régional (atmosphère, puis état PPP-RTK quand il existera).

Le résultat est publié sur la machine même (127.0.0.1), en lecture seule, selon un contrat écrit et
versionné, comme le contrat 22. Les **clients** du socle sont le contrôle qualité, le VBS+, la
station d'état PPP-RTK, la surveillance des bases et la mesure continue. Ce qui dépend d'un rover
(station virtuelle, session, sortie RTCM) reste calculé par rover.

Trois règles :

- **En ombre d'abord.** Le socle tourne à côté des calculs en place ; on compare ; il ne sert rien.
- **Repli.** Un client qui trouve le socle muet ou trop vieux reprend son propre calcul, seul.
- **Un client à la fois.** Chaque branchement est un réglage à part, éteint par défaut.

Le socle est un **programme C23 à part** (décision du propriétaire du 08/12/2026) : il ne tourne ni
dans le caster ni dans le hub, il publie sur 127.0.0.1 seulement, il est **éteint par défaut** et
c'est le back-office qui l'allume et le règle (§ 8). S'il tombe, ni le caster ni le hub ne tombent.
Aucune fonction nouvelle en Rust ; le Rust reste la référence.

## 5. Les risques

| Risque | Ce qui le limite |
| --- | --- |
| Un défaut du socle touche toutes les fonctions à la fois (aujourd'hui, un défaut n'en touche qu'une) | marche en ombre, repli de chaque client, un client à la fois, station témoin |
| Le socle ajoute du retard à chaque époque | retard mesuré en continu ; seuil fixé après la première mesure, tenu à l'étape 4 |
| Le gain est faible ou nul : le cœur réseau est déjà partagé | étape 4 : si le critère n'est pas tenu, on garde la mesure et on abandonne le partage, et on l'écrit |
| Les calculs « en double » ne donnent pas le même résultat ; en garder un seul change ce que voit l'opérateur | étape 3 : écarts comptés et expliqués avant tout branchement |
| La mesure coûte trop cher, ou remplit le disque en six mois | coût relevé à l'étape 1, plafond fixé ensuite ; résumé par heure ; purge essayée sur 190 jours simulés |
| Une mesure qui rassure à tort : le témoin couvre peu de zones | chaque rapport dit la part du territoire réellement contrôlée |
| Chiffres réglés sur les données qui servent à les valider | protocole et seuils gelés avant la mesure, épreuve lancée une seule fois (`AGENTS.md` § 4 ter) |
| Données personnelles dans les relevés | aucune position ni adresse ; vérifié par un essai |
| Action réelle par mégarde (Pi d'essai, station d'essai) | tout sur 127.0.0.1 ; rien sur le serveur d'essai ni la station d'essai sans accord écrit, et rien avant le 18/12/2026 |

## 6. Le plan

Chaque critère ci-dessous est écrit **avant** la mesure. **Tous les seuils sont à fixer après la
première mesure** : l'étape 1 commence par un relevé de départ, sans seuil, qui ne juge rien. Les
seuils sont ensuite écrits dans un protocole commité seul, puis gelés par un commit « gel : », avant
l'épreuve qu'ils jugent, lancée une seule fois (`AGENTS.md` § 4 ter). Un seuil changé après
l'épreuve serait un réglage, pas une preuve. Une étape = une PR. Tout est éteint par défaut et se
passe sur 127.0.0.1.

| Étape | Ce qu'on fait | Critère de réussite (écrit avant la mesure) |
| --- | --- | --- |
| 0 | Contrat du relevé et du socle (documents) : liste des champs, unités, versions | chaque client du § 4.2 y trouve tout ce qu'il calcule seul aujourd'hui ; relecture sans point bloquant |
| 1 | Mesure continue seule, au banc, sur les calculs en place : d'abord le relevé de départ (première mesure), puis l'épreuve | part des relevés de la minute présents sur 24 h, coût de la mesure en temps de calcul et en mémoire : **seuils à fixer après la première mesure** ; aucune position ni adresse de rover dans les relevés |
| 2 | Conservation et purge, sur 190 jours simulés | à tout moment : 0 relevé de plus de 182 jours (§ 4.1 bis) ; 0 relevé effacé plus d'une période de purge avant la borne ; place sur disque : **seuil à fixer après la première mesure** |
| 3 | Socle en ombre, au banc, sur un rejeu | pour le décodage, la veille et le cœur réseau : résultat identique au calcul en place, époque par époque, 0 écart ; tout écart voulu est nommé et justifié |
| 4 | Gain du partage, avec trois clients sur les mêmes bases | coût total avec le socle, comparé à la somme des coûts séparés de l'étape 1, et retard ajouté par époque : **seuils à fixer après la première mesure**. Seuil non tenu : partage abandonné, et écrit |
| 5 | Panne du socle (arrêt, gel, résultat trop vieux) | chaque client reprend seul son propre calcul ; délai de reprise et plus long trou toléré : **seuils à fixer après la première mesure** |
| 6 | Endurance de 30 jours au banc, socle en ombre et mesure allumée | les cinq règles déjà écrites de `docs/validation/format-endurance.md`, sans les changer |
| 7 | Premier client branché, au banc | qualité sur des jours d'épreuve jamais vus, comparée à celle de l'étape 1, et fausses fixations comptées par épisode : **seuils à fixer après la première mesure** |
| 8 | Machine réelle | hors de ce plan : seulement sur décision du propriétaire |

## 7. Décisions

### 7.1 Prises par le propriétaire le 08/12/2026

| N° | Décision | Ce qui est décidé |
| --- | --- | --- |
| 1 | Par quoi commencer | **la mesure d'abord** (étapes 0 à 2), le partage ensuite |
| 2 | Où vit le socle | **un programme C à part**, sur 127.0.0.1, éteint par défaut, piloté par le back-office |
| 3 | Conservation des mesures | **6 mois, purge à borne stricte, même définition que le hub** : 182 jours, aucune mesure ne vit plus que la valeur réglée (§ 4.1 bis) |
| 4 | Mesures et positions des rovers | **séparées** : les six mois valent pour les mesures de qualité et de coût ; les positions des rovers gardent leur règle |
| 5 | Seuils du plan | **tous à fixer après la première mesure** (§ 6) |

### 7.2 À prendre

| N° | Décision | Recommandation | Raison |
| --- | --- | --- | --- |
| 6 | Premier client branché sur le socle | **Le contrôle qualité** | il ne sert aucun rover : une erreur se voit à l'écran sans toucher un utilisateur |
| 7 | Station témoin réelle : quelle base retirer du réseau pour la contrôler ? | **Aucune pour l'instant** : témoin en rejeu, au banc | retirer une vraie base est une action réelle, et le témoin couvre peu de zones |
| 8 | Passage sur une vraie machine (étape 8) | attendre la fin de l'étape 6 | la règle du dépôt interdit tout sur le serveur d'essai et la station d'essai avant le 18/12/2026 sans accord |
| 9 | Jours gardés en détail avant le résumé par heure | **2 jours** | la valeur déjà conseillée pour le contrôle qualité (`QC_DETAIL_DAYS`) |
| 10 | Purge générale du hub (`RETENTION_DAYS`), qui n'est pas à borne stricte (§ 4.1 bis) : la corriger ? | **Oui, par une PR à part** | une seule définition de la borne dans tout le projet ; ce n'est pas le sujet de cette note |

## 8. Ce qui est paramétrable dans le back-office

Tout est **éteint par défaut**. Chaque réglage a son aide à l'écran, et le choix recommandé est
marqué avec sa raison. Deux cartes nouvelles, dans des onglets qui existent déjà : **Réseau ›
Calculs GNSS**, carte « Calcul partagé » ; **Système › Ressources**, carte « Mesure continue ».

| Réglage | Onglet | Aide affichée | Choix recommandé et raison | Par défaut |
| --- | --- | --- | --- | --- |
| Mesure continue | Système › Ressources | « Relève chaque minute la qualité du service et le coût du calcul. Ne sert rien aux rovers. » | allumer en premier, une fois l'étape 1 réussie : c'est elle qui prouve le reste | éteint |
| Période du relevé | Système › Ressources | « Temps entre deux relevés. » | 60 s : la même que l'endurance et que le bilan du VBS+ | 60 s |
| Jours gardés en détail | Système › Ressources | « Au-delà, il reste une ligne par heure. » | 2 jours : assez pour comprendre un incident, peu de place sur disque | 2 |
| Durée de conservation | Système › Ressources | « Aucune mesure ne vit plus longtemps que ce nombre de jours. 182 jours = 6 mois. » | 182 jours : la valeur « 6 mois » du projet, la même que dans Caster › Conservation des données ; réglage en jours, mêmes bornes que ce réglage du hub | 182 |
| Rapports (jour, semaine, 30 jours) | Système › Ressources | « Bilans écrits à partir des relevés. » | les trois : même forme que les rapports d'endurance | éteints |
| Seuils d'alerte de coût (temps par époque, mémoire) | Système › Ressources | « Alerte quand le calcul dépasse ce coût. » | à fixer après la première mesure ; aucune avant, pour ne pas inventer un seuil | aucune alerte |
| Calcul partagé | Réseau › Calculs GNSS | « Calcule une fois par époque ce que plusieurs fonctions calculent chacune. » | laisser éteint tant que l'étape 5 n'est pas réussie ; allume ou arrête le programme à part (127.0.0.1) | éteint, grisé |
| Mode du socle | Réseau › Calculs GNSS | « En ombre : calcule et compare, ne sert rien. Servi : les fonctions branchées l'utilisent. » | en ombre : aucun effet sur les rovers | en ombre |
| Fonctions branchées (contrôle qualité, VBS+, station d'état) | Réseau › Calculs GNSS | « Chaque fonction cochée utilise le socle au lieu de son propre calcul. » | le contrôle qualité d'abord : il ne sert aucun rover | aucune |
| Âge maximal du socle avant repli | Réseau › Calculs GNSS | « Passé cet âge, chaque fonction reprend son propre calcul. » | 10 s : la valeur déjà prévue pour l'état PPP-RTK | 10 s |
| Station témoin (base choisie, distance, durée de moyenne) | Réseau › Calculs GNSS | « Une vraie base laissée hors du réseau et contrôlée comme un rover. » | aucune base pour l'instant ; 5 km et 2 min, les valeurs livrées du VBS+ | aucune |

Éteindre la mesure continue n'efface pas les relevés déjà gardés : ils ne contiennent aucune donnée
personnelle et s'effacent à leur borne (§ 4.1 bis). Les positions des rovers ne passent par aucun
de ces réglages.
