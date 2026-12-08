# c_port/ppp-rtk — PPP-RTK régional (mission un agent, suite, partie 1)

Un **état** valable pour toute la région (horloge et biais de chaque satellite, ionosphère et
troposphère régionales avec leur incertitude), au lieu d'une correction d'observations par rover. En
C23, au-dessus des modules portés de `c_port/` et de `c_port/vbs-plus/`, sans les modifier.

Deux façons de le livrer :

1. **le flux d'état** (« SSR ») : un seul flux pour tous les rovers, encodé en messages et relu
   (`pr_message`) ;
2. **la station virtuelle d'état** : des observations RTCM comme celles du VBS+, fabriquées depuis
   l'état à la position du rover. C'est la forme qu'un récepteur qui n'accepte pas de corrections
   d'atmosphère régionales en espace d'état (l'UM980 est de ceux-là) peut recevoir. Elle sert de
   régime là où le VBS+ n'a ni triangle ni plan à proposer : au-delà de 50 km, dans un trou, au bord
   du réseau.

Spécification lue : branche `travail/ssr-regional-integrite` (`docs/ssr/modele-regional.md`, crate
`gnss-ssr-regional`). Ce n'est pas un portage ligne à ligne : pas d'oracle Rust, des essais propres
au C. Résultats : `docs/ppp-rtk/resultats.md`.

## Compiler et essayer

```sh
cd c_port/ppp-rtk
make                      # essais (gcc-14 par défaut)
make CC=clang-18
make normes               # gcc-14 et clang-18, -std=c23 -Wall -Wextra -Wpedantic -Werror, essais joués
make asan                 # essais sous ASan + UBSan (clang-18)
make fuzz FUZZ_SECONDS=30 # libFuzzer sur le lecteur des messages
```

Les bibliothèques de `c_port/` sont construites par leur Makefile dans `build/<cc>/base/` de ce
dossier ; les sources de `c_port/vbs-plus/src/` et la scène simulée du banc (`vp_scene.c`) sont
compilées ici pour les essais. Le banc de mesure est celui de VBS+ (`c_port/vbs-plus/banc/`).

## Modules (`src/`, `include/ppp_rtk/`)

| Fichier | Contenu |
|---|---|
| `pr_modele.[ch]` | modèle régional d'atmosphère d'une époque : ionosphère par satellite (plan sur la position, décalage par station et par constellation estimé avec les plans, résidu de chaque station interpolé en distance inverse), retard humide par station ramené à une hauteur commune (plan local pondéré chez l'utilisateur), contrôle des résidus (la station fautive est écartée pour son satellite ; avec quatre stations ou moins le satellite n'est pas servi), incertitude par fermeture (chaque station prédite par les autres), plafonnée par une loi de distance et augmentée hors de l'enveloppe des stations |
| `pr_etat.[ch]` | état du réseau : mesures de toutes les bases mises au niveau commun des ambiguïtés (`vp_niveau`), moins le modèle ; séparation en terme d'horloge de chaque satellite, horloge et biais de chaque base, retard humide de chaque base, ionosphère oblique, puis terme de phase et terme de code de chaque signal ; mesures en désaccord écartées. Station virtuelle d'état à une position quelconque, avec l'incertitude annoncée (un satellite trop incertain n'est pas rendu) |
| `pr_message.[ch]` | messages du flux : horloges, biais de code et biais de phase en IGS SSR (RTCM 4076), atmosphère régionale et références en messages privés (numéro provisoire 4090) ; constantes figées par satellite pour tenir dans la portée des champs, compteur de discontinuité par signal ; lecteur qui rassemble une époque |

## Essais

- `tests/t_modele.c` (5) : `un_champ_plan_est_rendu_exactement_et_son_incertitude_suit_la_distance`,
  `une_bosse_passe_dans_les_residus_et_la_fermeture_la_mesure`,
  `une_station_fautive_est_ecartee_pour_son_satellite`,
  `la_troposphere_est_un_plan_local_ramene_a_la_hauteur_de_l_utilisateur`,
  `l_enveloppe_et_les_cas_limites`.
- `tests/t_etat.c` (3, de bout en bout sur la scène simulée du banc) :
  `dans_le_reseau_la_station_d_etat_sert_le_rover_et_il_fixe_juste`,
  `dans_un_trou_a_plus_de_50_km_de_toute_base_la_station_d_etat_existe`,
  `l_etat_passe_par_les_messages_du_flux_et_sert_le_rover_de_la_meme_facon`.
- `fuzz/fz_message.c` : le lecteur des messages sur des octets quelconques (aucune graine binaire
  dans Git).

## Écarts aux règles du port (`c_port/REGLES.md`)

Comme `c_port/vbs-plus/` : code nouveau, sans équivalent Rust ligne à ligne, donc sans oracle ; les
essais comparent à des champs posés à la main ou à la vérité du simulateur.
