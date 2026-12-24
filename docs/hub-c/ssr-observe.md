# Corrections SSR et Ginan : ce qui est demandé, ce qui est observé (hub C)

Critères gelés avant le code : `docs/hub-c/ssr-observe-criteres.md` (commit `db6be6c`).
Résultats bruts de la passe unique : `docs/hub-c/ssr-observe-resultats-c.json` et
`docs/hub-c/ssr-observe-resultats-d.json`.

## D. Âges des corrections SSR par constellation

### Le problème

Pour chaque source SSR, le hub ne gardait qu'un seul âge d'orbite et un seul âge d'horloge :
celui de la correction **la plus récente** (`min_age`, colonnes `age_orbit_s` et `age_clock_s` de
`ssr_source_state`, en parité avec le Rust). Une source dont 8 satellites sont frais et 4 périmés
depuis une minute affichait « horloge 1 s » : les satellites périmés étaient invisibles.

### Ce qui change

- Nouveau réglage `ssr:ages_detail` (table `settings`), **éteint par défaut**, réglé par
  l'administrateur : `GET`/`PUT /api/v1/ssr/ages/settings`. Chaque changement est écrit au journal
  de modération (`ssr_ages_on`, `ssr_ages_off` avec le nombre de lignes effacées) et au journal du
  hub. Éteindre efface tout ce qui a été relevé. Une valeur illisible vaut « éteint » et est
  signalée (`setting_unreadable`).
- Allumé, `mh-ssr` calcule toutes les 10 s (au même moment que l'état des sources), pour chaque
  source SSR lue, à partir de son magasin de corrections en mémoire :
  - par constellation (lettre du codec : G, R, E, C, J, S, I ; une constellation sans satellite
    n'apparaît pas) et au total : le nombre de satellites, le nombre de satellites **exploitables**
    (orbite et horloge présentes et pas plus vieilles que les seuils du moteur, 120 s et 60 s, bornes
    comprises), et pour l'orbite et l'horloge : `n`, médiane, p95 (rang ⌈0,95 n⌉), maximum, au
    dixième de seconde ;
  - le tout dans la table `ssr_source_ages` (migration 0183, une ligne par source), écrite
    seulement si le réglage est toujours allumé au moment de l'écriture.
- `GET /api/v1/ssr/ages` rend `{enabled, sources[…]}` (vide si éteint), avec l'âge du relevé.
- `GET /api/v1/ssr` ne change pas : mêmes clés, réglage allumé ou éteint ; `min_age` est gardé
  tel quel (parité avec le Rust, aucune comparaison retirée).
- Vigie, page « Corrections SSR », détail des sources (français et anglais) : l'ancien chiffre
  s'appelle désormais « âge de la correction la plus récente ». Réglage allumé, chaque source SSR
  montre « satellites exploitables 14 sur 18 », puis une ligne par constellation (« G 8/12 · horloge
  méd. 1,2 s · p95 81,2 s · max 81,2 s ») et les seuils ; une note dit si le réglage est allumé ou
  éteint (et, éteint, que le chiffre affiché peut cacher des satellites périmés) ; l'administrateur
  a le bouton pour allumer ou éteindre.

### Fichiers

`c/rtkc-hub/src/ssr_ages.c` (calcul pur, sans base), `src/ssr_service.c` (écriture par mh-ssr),
`src/routes_ssr_obs.c` (routes), `vigie/ssr.js`, `crates/hub/migrations/0183_ssr_ages.sql`.
Écart voulu déclaré au banc : `c/rtkc-hub/banc/ecarts_c.json` (table `ssr_source_ages`, ligne 183
de `_sqlx_migrations`).

Retour arrière : `DROP TABLE ssr_source_ages; DELETE FROM settings WHERE key = 'ssr:ages_detail';
DELETE FROM _sqlx_migrations WHERE version = 183;`

### Essais

- `make ssr-ages-unitaire` (D1) : `tests/test_ssr_ages.c` sous ASan/UBSan ; `make ssr-ages-valgrind`.
- `make essai-ssr-ages` (D2, D3) : `tools/essai_ssr_ages.py`, hub C et mh-ssr sous ASan contre une
  base jetable et un faux caster local (`tools/faux_ntrip_ssr.py`) qui sert des trames fabriquées
  par `build/ssr-fabrique` (codec du dépôt). Tout sur 127.0.0.1.
- D4 : `scripts/test-hub-vigie-calculs.cjs` (groupe « Calculs GNSS » de `tools/essai_vigie_ui.py`).

## C. Ginan : demandé et observé

### Le problème

Le hub demande à Ginan de publier un flux SSR sur un point de montage de son caster
(`ssr_config.ginan_enabled`, `ginan_mountpoint`). Jusqu'ici, il ne regardait que deux choses : la
configuration qu'il avait écrite pour Ginan (`ginan_state.status`) et la présence d'une session de
source sur le caster (`stream.live`). Personne ne lisait ce flux : un Ginan qui publie des
corrections périmées, ou un flux vide, passait pour « en marche ».

### Ce qui change

- Nouveau réglage `ginan:observation` (table `settings`), **éteint par défaut**, réglé par
  l'administrateur : `GET`/`PUT /api/v1/ssr/ginan/observation/settings`, journalisé comme le
  précédent (`ginan_observation_on`, `ginan_observation_off`). Éteint, mh-poller ne se connecte pas
  au flux ; éteindre efface le dernier contrôle.
- Allumé, mh-poller (fil à part, toutes les 30 s) lit le point de montage de Ginan **comme un
  client** : client NTRIP du hub, sur le caster du hub seulement (`CASTER_HOST`/`CASTER_PORT`),
  avec le compte de service, 15 s au plus, connexion comprise. Il décode les messages SSR avec le
  codec du dépôt et les range dans un magasin de corrections qui garde aussi les corrections âgées
  (pour les voir) ; l'exploitation est jugée ensuite avec les seuils du moteur (120 s, 60 s).
- État observé : `absent` (point de montage non servi ou injoignable : la cause est le message du
  client NTRIP), `muet` (aucun message SSR en 15 s), `perime` (des messages SSR, aucun satellite
  exploitable : la cause dit l'âge des corrections les plus récentes), `publie`. Avec : octets,
  messages par type, âges par constellation (même forme qu'au point D), âges de l'orbite et de
  l'horloge les plus récentes.
- Divergence entre demandé et observé : Ginan demandé et flux pas `publie` ; ou Ginan non demandé
  et flux présent (« flux publié alors que Ginan est désactivé »). Ginan non demandé et rien de
  publié : pas de divergence. La date `depuis` est celle du premier contrôle où la divergence est
  apparue ; elle est gardée tant que la même divergence dure, effacée quand elle cesse.
- Journal de mh-poller : chaque changement d'état ou de divergence, avec sa cause (pas à chaque
  contrôle).
- `GET /api/v1/ssr/ginan/observation` rend le dernier contrôle (table `ginan_observation`,
  migration 0184). `GET /api/v1/ssr` ne change pas.
- Vigie, page Ginan (français et anglais) : nouveau panneau « Ginan : demandé et observé » dans les
  ajouts de la page, avec « Demandé » (configuration du hub, en direct), « Observé » (dernier
  contrôle), l'âge du contrôle, la divergence avec sa cause et son heure de début, ou « Demandé et
  observé concordent ». Lecture éteinte : « non observé (lecture éteinte) », rien d'inventé. Le
  bandeau existant (« Ginan en marche »…) et ses libellés ne changent pas : il continue de dire ce
  que dit la configuration écrite.

### Fichiers

`c/rtkc-hub/src/ginan_observe.c` (lecture et écriture, mh-poller), `src/ginan_observe_pur.c`
(état, divergence, causes ; sans base ni réseau), `src/poller_main.c` (fil), `src/routes_ssr_obs.c`
(routes), `vigie/ginan.js`, `crates/hub/migrations/0184_ginan_observation.sql`. Écart voulu
déclaré au banc : `c/rtkc-hub/banc/ecarts_c.json` (table `ginan_observation`, ligne 184 de
`_sqlx_migrations`).

Retour arrière : `DROP TABLE ginan_observation; DELETE FROM settings WHERE key =
'ginan:observation'; DELETE FROM _sqlx_migrations WHERE version = 184;`

### Essais

- `make ginan-observe-unitaire` et `make ginan-observe-valgrind` : `tests/test_ginan_observe.c`.
- `make essai-ginan-observe` (C1 à C7, C9) : `tools/essai_ginan_observe.py`, hub C et mh-poller
  sous ASan contre une base jetable et un faux caster local qui sert, ou ne sert pas, le point de
  montage de Ginan (trames fabriquées par `build/ssr-fabrique`). Aucun Ginan réel.
- C8 : `scripts/test-hub-vigie-calculs.cjs` (contrôles écrits par psql, comme mh-poller les
  écrirait, et dits comme tels).

## E. Essais sans sortie réseau

### Ce qui a été cherché

L'audit signalait qu'un essai de `make check` contactait igs.bkg.bund.de et rgpdata.ign.fr
(téléchargement des produits IGS de `src/survey.c`, qui ne se fait pas quand `SURVEY_DOWNLOAD=0`).

- Lecture du code : tout programme du hub lancé par les essais de `make check` reçoit
  `SURVEY_DOWNLOAD=0` (`tools/essai_premier_mdp.py` pour `socle.Hub`, `banc/banc.py` `env_hub`,
  `tools/compare_survey.py`, `tools/compare_gnss_ppp_live.py`, `scripts/e2e.sh`), ou ne cherche
  pas de produits (`tools/essai_ppp_blq.sh` donne ses fichiers de navigation à `mh-ppp post`).
  `mh-survey-cli` et l'oracle Rust réécrivent toutes les adresses de produits vers un miroir
  local (`http://127.0.0.1:18573/`). Les seuls appels à `mh_survey_find_products` sont dans
  `mh-ppp` (`survey`, et `survey_process` du service `live`).
- Mesure : `make -k check EXIGER_RUST=1` entier, sur `main` avant ces correctifs, sous la garde
  ci-dessous : **aucun** nom DNS demandé, **aucun** paquet vers une adresse extérieure, **aucun**
  CONNECT au mandataire (relevé brut : `docs/hub-c/ssr-observe-sans-sortie-main.json`, listes vides ; code 2 de `make` : un seul essai en échec, le groupe « grand réseau » de `essai-vigie-ui`, 11 879 rovers comptés sur 11 880, sans lien avec le réseau). Aucun essai de `make check`
  ne tente donc de télécharger quoi que ce soit dans cet état du dépôt : l'essai fautif n'a pas
  été retrouvé, et aucun essai n'a été changé pour ce point.
- Constat à part : une première passe sous `strace` (avec le réseau ouvert de la machine de
  travail) a vu Chrome (Google Chrome de marque, lancé par les essais Vigie avec
  `CSP_CHROME=/usr/bin/google-chrome`) demander `accounts.google.com` et `redirector.gvt1.com` au
  mandataire de l'environnement. Ce n'est pas le hub ni `survey.c`. Sous la garde, Chrome se voit
  hors ligne et n'essaie rien. Non corrigé ici.

### La garde : `tools/sans_sortie.py`

`tools/sans_sortie.py -- COMMANDE` lance la commande dans un espace de noms réseau neuf
(`unshare -n` ; root ou `sudo -n`) où seule la boucle locale existe, et relève toute tentative de
sortie :
- chaque paquet vers une adresse hors 127.0.0.0/8 et ::1 (pare-feu nftables de cet espace de
  noms seulement : la connexion est refusée tout de suite, sans attente, et notée) ;
- chaque nom demandé aux serveurs DNS de `/etc/resolv.conf` (un faux serveur local répond
  « refusé » et note le nom) ;
- chaque CONNECT envoyé au mandataire HTTP(S) de l'environnement s'il est sur la boucle locale
  (un faux mandataire répond 403 et note l'hôte).
La commande échoue (code 3) si elle a tenté une sortie, même si elle a réussi par ailleurs. Rien
n'est changé hors de l'espace de noms. Sans IPv6 dans le noyau, une connexion IPv6 échoue d'elle-
même sans qu'aucun paquet ne parte.

- `make essai-sans-sortie` (dans `make check`) : 198.51.100.1 refusée tout de suite et relevée ;
  127.0.0.1 acceptée et non relevée ; un nom DNS relevé ; une requête par le mandataire relevée.
  Il faut `unshare`, `ip`, `nft` et root ou `sudo` sans mot de passe ; sans eux l'essai échoue et
  le dit.
- `make check-sans-sortie` : `make check` entier sous la garde (relevé dans
  `build/sans-sortie.json`).

## Passe unique (critères gelés dans `ssr-observe-criteres.md`)

Une seule passe, le 22/12/2026, sur cette branche : `make -k -j16 check EXIGER_RUST=1` entier,
lancé sous la garde (`tools/sans_sortie.py`). Résultats bruts, non retouchés :
`ssr-observe-resultats-d.json` (âges SSR), `ssr-observe-resultats-c.json` (Ginan observé),
`ssr-observe-sans-sortie-branche.json` (relevé de la garde).

- `make check` : code 0, aucun « ÉCHEC » dans le journal ; garde : aucun paquet extérieur,
  aucun nom DNS, aucun CONNECT.
- D1 : 34 contrôles, 0 échec (ASan/UBSan et valgrind). D3 : vu 8 s après le départ ; GPS 8
  exploitables sur 12, âge d'horloge max 80,5 s ; Galileo 6 sur 6.
- C1 : 0 connexion en 90 s, réglage éteint. C2 : « publie » 45,8 s après l'allumage (seuil
  120 s), 18 exploitables, correction la plus récente 5,5 s, messages 1057, 1058, 1240, 1241.
  C4 : « périmé » 30,1 s après l'arrêt (seuil 150 s). C7 : lecture de 15,0 s.
  Unitaire : 21 contrôles, 0 échec (ASan/UBSan et valgrind).
- D4 et C8 : `test-hub-vigie-calculs`, 190 vérifications, OK.
- E1 : non atteint tel qu'écrit (aucun essai fautif trouvé, voir plus haut) ; E2 : atteint, mais
  mesuré par la garde (espace de noms réseau) et non par un relevé `strace` des appels
  `connect`/`sendto` (inutilisable ici : LSan refuse ptrace, et les sorties passent par un
  mandataire en 127.0.0.1) ; E3 : atteint (`essai_sans_sortie`, 8 contrôles).
