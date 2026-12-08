# Fuzzing des décodeurs

Espace de travail séparé (chaîne nightly et `cargo-fuzz`), hors de `cargo test --all`.

| Cible | Ce qui arrive de l'extérieur |
| --- | --- |
| `rtcm_framer` | octets bruts d'un flux NTRIP : tramage RTCM 3, décodeurs de chaque trame, `Feeder` du moteur |
| `rtcm_payload` | charge utile RTCM arbitraire déjà tramée (CRC valide) : atteint les décodeurs sans deviner le CRC |
| `rtcm_transfo` | messages de transformation 1021, 1023, 1025, 1026, 1027 : décodage, puis réencodage qui doit se relire à l'identique (pas encore dans la matrice de `fuzz.yml`) |
| `nmea_gga` | GGA d'un rover |
| `sourcetable_line` | lignes de sourcetable d'un caster amont |
| `ntrip_client` | réponse d'un caster (en-tête, ICY, corps chunked), servie sur la boucle locale |
| `localcaster_request` | en-tête de requête reçu par le caster local de la Station |
| `ubx_converter` | flux UBX brut d'un u-blox (trames brutes et trames à somme valide) |
| `sbf_converter` | flux SBF brut d'un Septentrio (blocs bruts et blocs à CRC valide) |
| `rinex_texte` | fichier d'observations déposé par un utilisateur : contrôle RINEX, compression et décompression CRINEX |
| `produits_texte` | lecteurs de fichiers du moteur : RINEX (observations, navigation), SP3, CLK, Bias-SINEX, ANTEX |

```bash
rustup toolchain install nightly && cargo install cargo-fuzz
cd fuzz
cargo +nightly fuzz run -O rtcm_framer -- -max_total_time=300
cargo +nightly fuzz fmt rtcm_framer artifacts/rtcm_framer/crash-…   # entrée fautive lisible
```

En CI (`.github/workflows/fuzz.yml`) : 60 s par cible sur une PR qui touche un décodeur, 15 min
chaque dimanche ; l'entrée fautive est gardée en artefact. Une entrée fautive corrigée devient un
essai unitaire dans le crate concerné.

`produits_texte` n'est pas encore dans la CI : quatre paniques connues de
`gnss-engine/src/products.rs` (audit du 10/11 : découpes non ASCII de `parse_rinex_obs` et de
`rinex_obs_epoch`, ligne ANTEX de moins de 8 octets, tri de `parse_clk` sur une époque NaN) la
feraient échouer d'emblée ; à ajouter à la matrice de `fuzz.yml` une fois ces lecteurs corrigés.

Le fuzzing tourne en `-O`, sans contrôle de débordement entier : un débordement y passe pour un
repli silencieux. Les mêmes entrées rejouées par `cargo test` (profil de mise au point) le
révèlent ; c'est ainsi qu'ont été trouvés les débordements de `time.rs` et de `sbf::svid_of`.

Entrées fautives corrigées : `regressions/<cible>/` (rejouables par `cargo +nightly fuzz run <cible>
regressions/<cible>/<fichier>`), chacune reprise par un essai unitaire.

| Cible | Trouvé | Correction |
| --- | --- | --- |
| `sbf_converter` | bloc GALRawINAV de 16 octets : `b[17]` lu hors limites, panique de la tâche d'entrée | `gnss-engine/src/sbf.rs`, essai `sbf::tests::fuzz_bloc_de_navigation_tronque` |
| `sbf_converter` | MeasEpoch annonçant `len2 = 0` avec des sous-blocs de type 2 : sous-bloc vide indexé, panique | `gnss-engine/src/sbf.rs`, essai `sbf::tests::fuzz_meas_epoch_len2_nul` |
| `rinex_texte` (mutation, avant la cible) | caractère multi-octet à cheval sur une colonne lue, « END OF HEADER » dans les deux lignes CRINEX : paniques de découpe | `gnss-engine/src/crinex.rs` et `rinexqc.rs`, essais `crinex::tests::colonnes_non_ascii_et_en_tete_tronque_refuses`, `rinexqc::tests::identifiant_de_satellite_non_ascii` |
