# Migration du banc de la station d'essai : critères et relevés (propriétaire)

Tiré de `docs/station/INSTALLATION.md` (ancien § 6) par la mission 52 : ces notes décrivent le
banc du propriétaire, pas le logiciel, et restent dans ce dépôt quand la Station part dans le
sien. Texte inchangé.

**Fiche d'exécution : migration-54.md** (5/11 : reprise à blanc, bascule,
vérifications, retour arrière ; répétition générale réussie sur un fausse station d'essai). Historique et
relevés ci-dessous.

Prévue quand la station sera jugée finie pour cet usage. Critères :

1. Une version publiée (ou un binaire construit et essayé sur le Pi 5 du propriétaire).
2. Chaque récepteur du banc (STN mosaic-X5, STN2 et STN3 UM980, STN4) en sortie RTCM 3, réglé
   avec les profils.
3. Une chaîne par récepteur, `antenna_group` commun, liaison au hub par récepteur (jetons).
4. Essai d'abord sur un récepteur, avec retour possible (`--rollback`), puis les autres.

Relevé du banc le 3/11 (lecture seule, valeurs sensibles masquées) :

- RTKBase 2.7.0 **modifié pour plusieurs récepteurs** : sections `receiver_stream_usb_*`
  (périphérique `/dev/serial/by-id/…`, format, port TCP local 5017 à 5019, service
  `rtkbase_receiver_streams`) et sorties `ntrip_A` à `ntrip_F` choisissant leur flux par
  `ntrip_x_source`. **L'importeur lit ce format depuis le 3/11** : une chaîne par récepteur, ses
  sorties, un mot de passe par sortie, toutes les chaînes dans un groupe d'antenne, doublons
  signalés. Depuis le 5/11, le mosaic (SBF) et le X20P (UBX) sont repris tels quels, la station
  convertissant leurs données brutes :

  ```sh
  rtkc-station --config /etc/rtkc-station/station.toml \
    --import-rtkbase /home/basegnss/rtkbase/settings.conf --enabled ntrip_a,ntrip_b,ntrip_c,ntrip_d
  ```

  (`--device main=/dev/serial/by-id/…` pour nommer le port du mosaic par son chemin stable ;
  `--rtcm-ready` seulement pour un récepteur passé en RTCM 3 par profil.) Le mosaic est en
  firmware 4.15.1 : l'utilisateur que RTKBase y a créé (ligne `login` de
  `receiver_cfg/Septentrio_Mosaic-X5_4.15.cfg`) est repris dans `secrets/septentrio-login` pour
  les commandes futures ; la lecture du SBF n'en a pas besoin.
  L'installateur (`--replace-rtkbase`) fait la même chose (`--device`, `--rtcm-ready` transmis)
  et arrête aussi les sorties C à F, `rtkbase_receiver_streams` et `rtkbase_analysis`, rétablis
  par `--rollback`.
- Formats : mosaic-X5 en SBF (converti en RTCM 3 par `str2str`, aussi servi sur le port 5016),
  X20P en UBX (converti dans la sortie NTRIP), les deux UM980 en RTCM 3. Les deux premiers sont à
  régler en RTCM 3 par profil (`--print-profile septentrio_mosaic`, `ublox_x20p`) ; le mosaic a un
  second port USB (`…-if04`) qui permet de le faire sans couper la sortie SBF de RTKBase. En
  transition, la station peut lire le RTCM 3 que RTKBase produit déjà sur le port 5016 (entrée TCP).
- Debian 13 aarch64, pas de Docker : binaire musl aarch64 et service systemd.

**Mise à jour du 5/11 (décision du propriétaire) : la station lit le SBF et l'UBX directement**
(« option B ») : les bases RTKBase et Centipède passent sans retouche du récepteur ; le décodeur
SBF est vérifié sur l'enregistrement du mosaic de la station d'essai. Les profils RTCM 3 restent possibles (sortie
native, sans conversion). Pour mémoire, la décision précédente :

**Décision du 3/11 (déléguée par le propriétaire) : régler les récepteurs en RTCM 3 natif plutôt
que d'écrire des décodeurs SBF ou UBX dans la station.** La sortie native ne passe par aucune
conversion, les profils sont déjà écrits et relus par les récepteurs simulés ; un décodeur
(observations et éphémérides de quatre constellations) est un gros chantier, à n'ouvrir que pour
un récepteur incapable de sortir du RTCM 3. Essai côte à côte, sans couper STN ni STN4 :

- **mosaic-X5** : `rtkc-station --print-profile septentrio_mosaic --port usb2` donne les
  commandes pour le **second port USB** (`/dev/serial/by-id/usb-Septentrio_…-if04`, ttyACM2) ;
  `USB1` (SBF de RTKBase) n'est pas touché et rien n'est gravé (couper l'alimentation défait
  l'essai ; `--persist` une fois validé). À appliquer par l'interface web du récepteur ou RxTools.
  `setPVTMode, Static` et la position fixe changent le mode de calcul du récepteur, pas ses
  mesures SBF. La station lit alors le port `…-if04`.
- **X20P** : `--print-profile ublox_x20p --port usb` ajoute le RTCM 3 à l'UBX sur son unique port
  USB (couche RAM seulement). RTKBase continue de décoder l'UBX et ignore le RTCM ; la station lit
  le flux partagé `tcp://127.0.0.1:5018` (service `rtkbase_receiver_streams`) et écarte l'UBX
  (resynchronisation des trames). Le X20P ne sort pas d'éphémérides en **RTCM natif** (le firmware
  HPG 2.11 ne propose en sortie RTCM que 1005, 1006, MSM4/MSM7, 1230 et 4072) ; il les donne en
  UBX (`RXM-SFRBX`). Avec le profil « sortie brute » (UBX), la Station produit elle-même les
  1019/1042/1046 ; en RTCM natif, elle les prend d'une entrée `role = "ephemeris"` (autre chaîne
  ou flux d'éphémérides du hub, manuel § 14).
- Les envois aux récepteurs restent au propriétaire (outil du constructeur), ou à la station au
  jalon 5 avec relecture et accusé ; un agent n'envoie aucune commande série.
- À corriger côté RTKBase en attendant : STN2 et STN3 lisaient le même flux (même UM980) et le
  second UM980 n'était lu par aucune sortie. STN3 est désactivé par le propriétaire depuis le 3/11
  (11 h). STN2 passe sur le second UM980 avec `deploy/rtkbase-54/corriger-stn2-54.sh`, lancé par le
  propriétaire : diagnostic par défaut, puis `--appliquer`, `--stn3` pour réactiver STN3 sur son
  UM980, `--annuler` pour revenir.
- `rtkbase_receiver_streams` n'est pas activé pour lui-même. Au démarrage, il est lancé parce que
  les sorties NTRIP l'exigent (`Requires=`, relevé). Cette dépendance lie aussi STN
  (récepteur principal) à ce service : s'il s'arrête, STN s'arrête. Le script l'active.
- Toutes les sorties annoncent la position et l'antenne (`ADVNULLANTENNA`) du récepteur principal,
  ce qui n'est juste que sur une antenne commune.
