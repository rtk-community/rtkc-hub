# Données pour reproduire le défaut Galileo (banc lignes de base, 11/11/2026)

Sur les vraies données du banc « lignes de base réelles » (jeu 4), `gnss-ppp` n'utilise **aucun
satellite Galileo** avec des éphémérides radiodiffusées : en Galileo seul, « pas assez de satellites
utilisables (0) » à chaque époque ; en GPS + Galileo, seuls les signaux GPS sont retenus. MRTKLIB fixe
Galileo sur les mêmes fichiers. Ce n'est pas l'appariement des signaux de deux récepteurs : une station
contre elle-même échoue de la même façon. Piste : lecture ou choix des éphémérides Galileo du fichier
de diffusion (`crates/gnss-engine/src/products.rs`, `parse_rinex_nav`, puis la sélection dans
`NavStore`). Le banc IGS (jeu 2) ne l'a pas vu : il utilisait des orbites précises.

Ces deux fichiers suffisent à le reproduire sans accès aux archives GNSS. Données publiques.

| Fichier | Contenu | Origine |
| --- | --- | --- |
| `BRDC00WRD_S_20262990000_01D_MN.rnx.gz` | éphémérides radiodiffusées multi-constellations du 26/10/2026 (jour 299), RINEX 3.05, celles qu'a utilisées le banc | BKG, `https://igs.bkg.bund.de/root_ftp/IGS/BRDC/2026/299/BRDC00WRD_S_20262990000_01D_MN.rnx.gz`, fichier inchangé |
| `TLSG00FRA_R_20262990000_01H_30S_MO.crx.gz` | observations de TLSG (Toulouse, Septentrio PolaRx5TR, antenne TRM59800.00 NONE), 26/10/2026 de 00:00:00 à 00:59:30 GPS, 30 s, 120 époques | BKG, `https://igs.bkg.bund.de/root_ftp/EUREF/obs/2026/299/TLSG00FRA_R_20262990000_01D_30S_MO.crx.gz` : les 6 579 premières lignes du fichier du jour décompressé (en-tête inchangé), recompressées en Hatanaka (`hatanaka.rnx2crx`) puis gzip |

## Reproduire

`gnss-ppp ppk` ne lit pas le Hatanaka : décompresser d'abord (`pip install hatanaka`).

```bash
gunzip -c TLSG00FRA_R_20262990000_01H_30S_MO.crx.gz | python3 -c "import sys,hatanaka;sys.stdout.buffer.write(hatanaka.crx2rnx(sys.stdin.buffer.read()))" > tlsg.rnx
gunzip -c BRDC00WRD_S_20262990000_01D_MN.rnx.gz > brdc.rnx
for s in G E; do
  gnss-ppp ppk --base-obs tlsg.rnx --rover-obs tlsg.rnx --nav brdc.rnx --systems $s --elev 15 --q 0 --json ppk-$s.json
  gnss-ppp post --obs tlsg.rnx --nav brdc.rnx --systems $s --mode kinematic --no-ar --json post-$s.json
done
```

Observé le 11/11/2026 (`main` à `bdff4e4`, image du banc) :

| Commande | GPS (`G`) | Galileo (`E`) |
| --- | --- | --- |
| `ppk` (TLSG contre elle-même) | 119 époques calculées sur 120, 114 fixées, signaux `G1C G2W G5Q` | 0 sur 120, signaux vides, « pas assez de satellites utilisables (0) » |
| `post` (position autonome) | 119 positions | 0 position |

Attendu : Galileo utilisable comme GPS (TLSG suit E1C, E5a Q, E5b Q, E6B, E5 AltBOC Q). Sur le jour
entier, `post` en Galileo seul donne 615 positions sur 2 880 époques : le défaut n'est donc pas
total à toute heure, ce qui oriente vers le choix d'éphéméride (I/NAV ou F/NAV, âge, validité) plutôt
que vers le décodage des observations.

## Cause et correction

Ni la lecture du RINEX ni le choix I/NAV ou F/NAV : le magasin d'éphémérides (`NavStore`) ne gardait
que **douze jeux par satellite et par message**. Douze jeux font un jour en GPS (un toutes les 2 h),
mais deux heures en Galileo (un toutes les 10 min). Des 5 690 enregistrements Galileo de ce fichier
(2 845 I/NAV, 2 845 F/NAV, 30 satellites), il en restait au plus 720, tous de la fin du jour : rien
d'utilisable avant 20 h environ, d'où les 615 positions sur 2 880. BeiDou (un jeu par heure) perdait de
même sa première demi-journée.

Le magasin purge maintenant par ancienneté. Un flux temps réel garde 4 h depuis le jeu le plus récent
(`RETENTION_FLUX_S`, jamais moins de douze jeux) ; un fichier de navigation ou un enregistrement rejoué
(`post`, `ppk`, `post --rtcm`, archives) garde tout. Après correction, sur cette heure :

| Commande | GPS (`G`) | Galileo (`E`) | GPS + Galileo |
| --- | --- | --- | --- |
| `ppk` (TLSG contre elle-même) | 119 sur 120, 115 fixées | 120 sur 120, 88 fixées, signaux `E1C E5Q E6B E7Q E8Q` | 120 sur 120, 117 fixées, 12,6 satellites en moyenne |
| `post` (position autonome) | 119 positions | 120 positions | 120 positions |

L'époque GPS manquante est la première (00:00:00) : le fichier n'a pas de jeu GPS avant celui de
02:00:00, à plus de 2 h de l'instant d'émission. Test : `crates/gnss-engine/tests/galileo_brdc.rs`.
