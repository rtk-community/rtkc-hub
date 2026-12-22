# Ginan observé, âges des corrections SSR, essais sans sortie : critères de réussite (gelés)

Ce fichier est commité **seul, avant tout correctif** (« gel : »). Les seuils ci-dessous ne
changent plus ; les correctifs sont jugés sur eux, en une seule passe des scénarios. Hub C
(`c/rtkc-hub`) seulement ; tout tourne sur 127.0.0.1 (base PostgreSQL jetable, faux caster NTRIP
écrit dans l'essai). Aucun code Rust ; aucune comparaison avec le Rust retirée.

## Comportement d'avant, relevé dans le code

- **C. Ginan.** `GET /api/v1/ssr` rend `ginan` = ligne `ginan_state` écrite par le service
  (`mh-ssr` / `gnss-ssr`) : état de la **configuration** écrite pour Ginan (`written`,
  `unchanged`…) et présence d'une session de source sur le caster (`stream.live`). Personne ne lit
  le flux que Ginan publie : âge des corrections, satellites et types de messages ne sont pas
  connus. La page Vigie montre « Ginan en marche » dès que la configuration est écrite et qu'une
  source est connectée ; « Ce que Ginan publie » liste ce que le hub **demande** à Ginan.
- **D. Âges SSR.** Les statistiques d'une source SSR (`ssr_source_state.age_orbit_s`,
  `age_clock_s`) sont le **minimum** des âges des satellites (`min_age`, `src/ssr_service.c`) : un
  seul satellite frais cache tous les autres, même périmés. Rien ne donne le nombre de satellites
  exploitables ni la dispersion des âges.
- **E. Essais.** L'audit a relevé qu'un essai de `make check` contacte des serveurs extérieurs
  (igs.bkg.bund.de, rgpdata.ign.fr), depuis `src/survey.c` (téléchargement des produits IGS).

## Définitions communes (C et D)

- Seuils d'exploitation = ceux du moteur PPP (`ge_ssr_options_default`) : orbite **120 s**,
  horloge **60 s**. Âge d'une correction = heure de calcul − époque de la correction.
- Satellite **exploitable** : orbite ET horloge présentes, âge d'orbite ≤ 120 s ET âge d'horloge
  ≤ 60 s.
- Pour chaque constellation (lettre RINEX) et pour l'ensemble : nombre de satellites ayant une
  orbite ou une horloge, nombre d'exploitables, et pour l'orbite et pour l'horloge séparément : n,
  **médiane** (moyenne des deux valeurs du milieu si n est pair), **p95** (rang le plus proche :
  valeur de rang ⌈0,95 n⌉ dans l'ordre croissant), **max**. Valeurs rendues au dixième de seconde.

## Critères

| # | Scénario | Critère chiffré |
|---|---|---|
| D1 | calcul pur (`make ssr-ages-unitaire`, ASan/UBSan et valgrind) | magasin GPS de 20 satellites dont les âges d'horloge sont 1, 2, … 19 s et 300 s, âges d'orbite 10 s, et un satellite avec orbite sans horloge : n = 21, exploitables = 19, horloge n = 20, médiane 10,5 s, p95 19 s, max 300 s ; orbite n = 21, médiane 10 s ; constellation absente du magasin : absente du résultat ; magasin vide : n = 0, statistiques nulles ; satellite d'horloge à 60,0 s exploitable, à 60,1 s non |
| D2 | réglage | éteint par défaut ; tant qu'il est éteint : `mh-ssr` n'écrit aucune ligne d'âges, `GET /api/v1/ssr` a exactement les mêmes clés qu'avant (aucune clé ajoutée), la route des âges dit « éteint » ; réglage par l'administrateur seulement (403 pour un opérateur) ; éteindre efface les âges gardés |
| D3 | `mh-ssr` et une source SSR servie par le faux caster : GPS 8 satellites frais (renvoyés toutes les 5 s) et 4 satellites envoyés une seule fois au départ (orbite à −100 s, horloge à −50 s), Galileo 6 satellites frais | réglage allumé, 45 s au plus après le départ : GPS n = 12, exploitables = 8, max de l'âge d'horloge > 60 s ; Galileo n = 6, exploitables = 6, max de l'âge d'horloge ≤ 20 s ; total exploitables = 14 sur 18 ; au même instant `ssr_source_state.age_clock_s` (minimum, gardé pour la parité avec le Rust) ≤ 20 s (preuve que le minimum cachait les 4 périmés) |
| D4 | Vigie (page SSR, FR et EN) | par source : satellites exploitables « 8 sur 12 » et médiane / p95 / max par constellation, en français et en anglais ; l'ancien âge affiché dit qu'il est celui de la correction **la plus récente** ; réglage éteint : la page le dit, rien d'inventé |
| C1 | réglage (Ginan observé) | éteint par défaut ; tant qu'il est éteint, en 90 s de `mh-poller` : **0** connexion au point de montage de Ginan sur le faux caster, `GET /api/v1/ssr` inchangé (mêmes clés), la route de l'observation dit « éteint », observation nulle ; réglage par l'administrateur seulement ; éteindre efface l'observation |
| C2 | allumé ; Ginan demandé (`ginan_enabled`), flux SSR publié sur le point de montage de Ginan : GPS 10 et Galileo 8 satellites frais toutes les 5 s | 120 s au plus après l'allumage : observé « publie », 18 exploitables (G 10, E 8), âge de la correction la plus récente ≤ 15 s, types de messages reçus listés ; demandé et observé concordent (aucune divergence) |
| C3 | allumé ; Ginan demandé, point de montage non servi (sourcetable) | observé « absent » avec la cause du client NTRIP ; divergence vraie, cause datée (`depuis`) ; sur deux contrôles successifs : date du contrôle avancée, `depuis` inchangé |
| C4 | allumé ; Ginan demandé, flux qui n'envoie plus que des corrections vieillies | observé « périmé » (aucun exploitable, âges rendus), divergence vraie, cause disant l'âge ; 150 s au plus après l'arrêt des corrections fraîches |
| C5 | allumé ; Ginan **non** demandé, flux SSR frais publié sur son point de montage | divergence vraie : « flux publié alors que Ginan est désactivé » |
| C6 | allumé ; Ginan non demandé, rien de publié | observé « absent », aucune divergence |
| C7 | lecture | le hub ne lit que le caster du hub (`CASTER_HOST`/`CASTER_PORT`, 127.0.0.1 à l'essai), en client NTRIP avec le compte de service ; aucune autre adresse contactée ; lecture bornée (15 s au plus par contrôle) |
| C8 | Vigie (page Ginan, FR et EN) | « Demandé » et « Observé » montrés séparément ; une divergence est dite avec sa cause et sa date ; réglage éteint : « non observé (lecture éteinte) », sans état inventé ; les libellés existants de la page restent (essais Vigie existants inchangés et verts) |
| C9 | journaux | allumer et éteindre chacun des deux réglages est écrit au journal de modération (compte) et au journal du hub ; un contrôle en échec laisse sa cause au journal de `mh-poller` |
| E1 | essai fautif | l'essai qui lance un programme du hub sans `SURVEY_DOWNLOAD=0` est nommé, et corrigé pour ne plus rien télécharger ; aucun essai affaibli ni sauté |
| E2 | `make check` entier | sur une passe complète avec relevé des appels `connect`/`sendto` de tous les processus : **0** tentative vers une adresse qui n'est pas de boucle locale (127.0.0.0/8, ::1) |
| E3 | garde | si c'est faisable simplement : un contrôle qui fait échouer un essai lancé sous lui dès qu'il tente une connexion extérieure, lui-même essayé (une tentative volontaire vers 198.51.100.1, adresse de documentation jamais routée, le fait échouer ; une connexion à 127.0.0.1 passe) ; sinon, dit et expliqué dans le compte rendu |
| P | passe | scénarios C, D et E dans `c/rtkc-hub/tools/`, lancés par `make check` ; une seule passe sur les correctifs, résultats bruts commités avec les scripts ; aucun seuil de ce fichier changé après ce commit |

Les écarts voulus avec le hub Rust (tables et migrations propres au hub C, routes `c_seul::`) sont
déclarés là où le dépôt liste ses écarts voulus (`c/rtkc-hub/banc/ecarts_c.json`,
`tools/routes_rust.py`), sans retirer aucune comparaison.
