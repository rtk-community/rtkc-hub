# Règles du port C (`c_port/`)

Règles communes à tous les lots du port C. Le `README.md` dit, lot par lot, ce qui est porté et
comment le prouver.

## 1. Norme C

- C23, compilé sans aucun avertissement par gcc-14 et clang-18 :
  `-std=c23 -Wall -Wextra -Wpedantic -Werror` (`make normes`). POSIX.1-2008.
- Interdits : `constexpr`, `#embed`, `memset_explicit`, littéraux `0b…`.
- À utiliser : `[[nodiscard]]`, `ckd_*` (`<stdckdint.h>`) ; les secrets sont effacés par
  `OPENSSL_cleanse`.
- `-ffp-contract=off` : aucune fusion multiplication-addition, les flottants doivent être
  identiques au bit près à ceux du Rust.

## 2. Bibliothèques

- Calcul GNSS : libc et libm seulement.
- Bibliothèques permises, en tout : OpenSSL, libpq, zlib, jansson, libevent 2.1 (§ 3), et SQLite dans les limites
  du § 2 bis.

### 2 bis. Exception SQLite (décision du propriétaire du 27/11/2026)

- SQLite est permis **pour le GeoPackage d'`espace-rover/releve` seulement** (`couches.rs`,
  porté dans `rover/src/rl_couches.c`). Aucun autre module ne l'utilise ; on ne réécrit pas
  SQLite.
- Même version que celle que compile le Rust : rusqlite 0.41 « bundled », soit libsqlite3-sys
  0.39.1, SQLite 3.54.1. Le paquet du système (3.45.1) n'est pas utilisé.
- L'amalgamation n'est pas dans le dépôt : `tiers/bibliotheques.sh sqlite` la télécharge, vérifiée,
  dans `tiers/sources/sqlite/` (version, origine et empreintes dans [`../tiers/sqlite/`](../tiers/sqlite/LISEZMOI.md)).
- Elle est compilée comme code tiers : en-tête en `-isystem`, sans nos options `-Werror` ni
  `-Wpedantic`, avec les mêmes `-DSQLITE_*` que le `build.rs` de libsqlite3-sys 0.39.1 en mode
  « bundled ». `make normes` ne la vérifie pas : notre code, lui, reste en C23 sans aucun
  avertissement.

## 3. Réseau et entrées-sorties

- Réseau sur libevent 2.1 (une boucle, un fil) ; TLS par OpenSSL.
- Port série : termios POSIX ; au banc, une paire pseudo-terminal (`openpty`/`posix_openpt`).
- Aucune connexion extérieure : 127.0.0.1 et faux serveurs seulement.

## 4. Preuves

- Parité au bit près avec un oracle Rust séparé (`oracle*/`, espace de travail cargo vide,
  dépendances par chemin, `cargo build --offline --locked`) ; seule tolérance : un NaN calculé
  vaut un NaN. Nombre de cas donné par fonction.
- Bancs Rust/C sur 127.0.0.1 pour le réseau (octets émis, réponses, fichiers écrits).
- `make asan` propre (fuites comprises), valgrind échantillonné propre, libFuzzer (clang-18) sur
  chaque nouvelle entrée lue, sans plantage.
- Aucun fichier Rust modifié ; aucun secret, binaire, corpus ni `crash-*` dans Git (le code tiers
  du § 2 bis est la seule source étrangère versionnée).

## 5. Salle blanche

Ne pas lire les branches `cursor/*`, le code de vbsd, `patches/vbsd*`, `docs/vbs.md`,
`docs/variante/`, une note interne.

## 6. Dérogations

Un lot qui s'écarte de ces règles l'écrit dans son README, avec la raison, et l'écart est
ajouté ici.

### `c_port/caster/` (copie de travail du caster d'origine, mise aux normes sans changement de comportement)

Le caster d'origine (BSD 3 clauses) n'est pas un portage depuis le Rust : sa
référence est le caster lui-même (amont + `patches/caster/`), comparé par la suite d'essais
d'origine et par `c_port/caster/banc/`. D'où ces écarts, chacun justifié par « même
comportement » :

| Règle | Écart | Raison |
|---|---|---|
| § 2 (bibliothèques) | **json-c** (API JSON) et **libcyaml** (configuration YAML) gardées | dépendances éprouvées du caster d'origine ; les remplacer changerait le format exact des réponses JSON et la lecture de la configuration |
| § 1 (POSIX.1-2008) | `vasprintf` (POSIX.1-2024, glibc 2.1) déclarée seule dans `caster/posix2024.h`, avec son prototype POSIX.1-2024 et un contrôle de la version de la glibc | journaux et messages GELF du caster d'origine ; la glibc 2.39 n'a pas de mode POSIX.1-2024 et ne la déclare qu'en mode GNU |
| § 1 (POSIX.1-2008) | `realpath`, `strptime` (option XSI de POSIX.1-2008) déclarées une à une dans `caster/compat.h` | appelées par le caster d'origine (chemin de la configuration, dates) |
| § 1 | `strsep`, `daemon`, `vsyslog` (BSD 4.x, glibc et FreeBSD) déclarées dans `compat.h` | idem ; `strsep` garde les champs vides, ce que `strtok_r` ne fait pas |
| § 1 | `pthread_tryjoin_np` (GNU ; FreeBSD : `<pthread_np.h>`), déclarée dans `compat.h` | récupération sans attente des fils des tâches (jobs.c) |
| § 1 | `timersub`, `timercmp`, `M_PI` définis dans `compat.h` (mêmes définitions que la glibc) | macros BSD/XSI absentes en POSIX.1-2008 de base |
| § 1 | `<getopt.h>` inclus avant `<unistd.h>` (main.c) | en POSIX strict, la glibc remplace `getopt` par `__posix_getopt`, qui ne permute pas les arguments : la ligne de commande serait lue autrement |
| § 1 | `<linux/tcp.h>` pour `struct tcp_info` (api.c, sous `__linux__`) | la glibc ne la montre qu'en mode `_DEFAULT_SOURCE` ; mêmes champs, mêmes places |
| § 3 (réseau sur libevent) | appels et signaux du caster d'origine laissés tels quels (`signal(SIGPIPE, SIG_IGN)`, `evdns`, boucles et fils existants) | programme, pas bibliothèque ; aucun changement de comportement dans ce lot |
| § 1 (secrets effacés) | pas d'effacement des secrets ajouté | ce serait un changement de comportement (mémoire) ; noté en piste d'amélioration |
| § 4 (oracle Rust) | pas d'oracle Rust | l'oracle est le caster de référence lui-même ; voir `c_port/caster/banc/README.md` |
| § 4 (libFuzzer) | `fuzz_request` inclut `caster.c` (lié sans `caster.o`) | `caster_new` y est `static` ; inclure le fichier évite de modifier le caster pour l'essai |

## 7. Fonctions propres au C (absentes du Rust)

Règle du dépôt : **une nouveauté du C est désactivée par défaut** (ou ne fait rien sans l'accord
d'une personne), et son écart au Rust est déclaré ici, dans le banc qui le vérifie et dans le
`CHANGELOG.md`. Cette rubrique recense, pour la Station (`station-reseau`, `station`,
`station-majour`), ce que le C fait et que le Rust ne fait pas ; la Station Rust de référence
répond 404 (ou ignore le champ) pour chacune des routes ci-dessous, ce que `banc/api.py` vérifie.

| Fonction propre au C | Où | Par défaut | Preuve |
|---|---|---|---|
| Réglages `maj_canal` (stable ou essai), `maj_auto` (jamais, correctifs, toutes), `maj_creneau` (01:00, 03:00, 05:00), `maj_accord` (accord donné à une offre précise, maintenant ou à un créneau) : l'administrateur décide quelle offre du hub s'installe, quand | `vigie.json`, `st_vigie.c` (`st_vigie_maj_decide`, `st_vigie_maj_consent`), crochet `st_upd_set_consent` de `station-majour/src/st_update_run.c` | **aucune installation sans accord** : `maj_auto` = « jamais », canal et créneau sans choix. Le Rust installe toute offre du hub dans la fenêtre du hub ; ce comportement reste disponible en choisissant « toutes » (écart déclaré ici et dans le CHANGELOG) | `tests/c_vigie.c` (défauts, « toutes » choisi, correctifs, accord), essai `tools/essai_vigie_maj_hub.py` (défauts : l'offre attend ; « toutes » choisi : elle s'installe, code 75), `banc/api.py`, `scripts/test-station-vigie-systeme.cjs` |
| `journaux_jours` : durée de conservation des journaux de la Station | `st_vigie.c` (`st_vigie_journaux_purge`) | 0 = sans limite de durée (journaux bornés en taille seulement, comme le Rust) | `tests/c_vigie.c`, `banc/api.py` |
| `GET`/`POST /api/vigie/maj` (offre du hub, historique, « Installer », « Programmer », « Retirer l'accord ») | `st_api_vigie.inc` | lecture seule ; l'écriture exige la session et la même origine ; rien n'est installé sans l'action de l'administrateur | essai hub ci-dessus, `banc/api.py` |
| `GET`/`POST /api/vigie/sauvegarde` (« Créer une sauvegarde » des réglages) | `st_vigie.c` (`st_vigie_sauvegarde`) | lecture seule ; la copie (0600) ne se fait que sur POST connecté | `tests/c_vigie.c`, `banc/api.py` |
| `POST /api/vigie/hub/relancer` et `GET /api/vigie/hub/relance` (relancer la liaison au hub depuis la page État) | `st_hub_run.c`, `st_shared.c` | rien sans clic de l'administrateur | `banc/api.py`, `make essai-vigie-station` |
| `GET`/`POST /api/vigie/hub/moyenne` (demander au hub une nouvelle moyenne de 24 h : antenne déplacée, changée, récepteur changé ; contrat `docs/contrat-api/23-demande-moyenne.md`) | `st_hub_run.c`, `st_api_vigie.inc` | rien n'est lancé sans l'accord d'un opérateur du hub (décision du propriétaire du 17/12/2026) ; sans liaison reliée, bouton éteint | `make essai-vigie-moyenne-hub`, `banc/api.py` |
| `GET /api/flux/coupures` et `GET /api/flux/compteurs` (coupures et compteurs des flux, pages Flux) | `st_vigie.c`, `st_api_vigie.inc` | lecture seule | `tests/c_vigie.c`, `banc/api.py` |
| `POST /api/records/push/retry` (relancer l'envoi des enregistrements) et `POST /api/records/purge` (« Faire de la place » : jours plus vieux que N jours, jamais le jour en cours ; aperçu sans suppression) | `st_api_vigie.inc`, `st_vigie.c` | rien sans POST connecté ; la suppression n'a lieu que sur confirmation | `tests/c_vigie.c`, `banc/api.py` (absente du Rust : 404) |
| `POST /api/diagnostics/run` (« Relancer le bilan », « Lancer un test complet ») | `st_api.c` (`diag_run`), `st_diag.c` | rien sans POST connecté ; jamais lancé pendant le banc de parité | `banc/api.py`, `make essai-vigie-station` |
| Réglages groupés de la page Réglages : `POST /api/vigie/settings/apply`, `GET /api/vigie/settings/export`, `POST /api/vigie/settings/import`, `POST /api/vigie/reset`, `GET /api/vigie/reglages` ; commune, pays et durée de conservation des historiques | `st_settings.c` (`st_settings_extra_*`, `st_settings_factory_text`), `st_api_vigie.inc` | écriture seulement sur POST connecté ; copie gardée et contrôle de la configuration avant toute écriture | `tests/c_vigie.c`, `banc/api.py`, `scripts/test-station-vigie-reglages.cjs` |
| Données Vigie : `GET /api/vigie`, `/api/vigie/access`, `/api/vigie/settings`, `/api/vigie/24h`, `/api/vigie/rovers`, `/api/vigie/references`, `/api/pilier/history`, `/api/hub/history`, `/api/flux/disponibilite`, `/api/flux/constellations`, `/api/flux/skymap`, historiques par seaux de 5 min, journal des accès à la page | `st_vigie.c`, `st_api_vigie.inc` | historiques gardés 182 jours (RGPD : rien de personnel) ; **journal des accès avec adresse IP désactivé** (`journal_acces`) ; rovers : identifiant salé | `tests/c_vigie.c`, `banc/api.py` |
| Réglage `recepteurs_experimentaux` : reconnaissance du Quectel LG290P et des Septentrio mosaic-G5 P3H et P6 (nom du port série ou message 1033), clé `experimental` de chaque chaîne dans `GET /api/vigie`, carte « Récepteurs expérimentaux » de Système › Récepteurs ; lecture seule, **aucune commande envoyée au récepteur** ; voir `docs/station/recepteurs-experimentaux.md` | `st_rx_exp.c`, `st_vigie.c` (`experimental_json`), `vigie/systeme-recepteurs.js` | **coupé** ; coupé, aucune clé ajoutée aux réponses | `tests/c_vigie.c` (`c_rx_experimentaux`), fuzz `sr_vigie`, `banc/api.py`, `scripts/test-station-vigie-systeme.cjs` |
| Liste des antennes de l'IGS : `/api/antennes*` | `station-antennes` | mise à jour seulement sur POST connecté | `make essai-vigie-station` |
| **Heure d'abord** (correction de sécurité, Raspberry Pi sans pile d'horloge : l'heure repart en retard après une coupure de courant puis est remise à l'heure d'un coup) : `rtkc-station --attendre-heure N` (ExecStartPre du service : attente bornée de la synchronisation, lue par `adjtimex`, puis démarrage quoi qu'il arrive) ; silences et trous de flux mesurés sur l'horloge monotone (`last_frame_mono_ms` des entrées, alertes de la surveillance, trous du diagnostic, coupures et disponibilité de la Vigie) ; événement `clock_step` « heure corrigée de N s » (clé `horloge`) dans `events` de `/api/monitor`, le journal et le rapport au hub | `station/src/st_horloge.c`, `station-reseau/bin/rtkc_station.c`, `st_chaines.c`, `st_monitor_run.c`, `st_diag_rx.c`, `st_vigie.c` (`st_vigie_clock_step`), `deploy/station/rtkc-station.service` | **actif** (correction de sécurité, voir le CHANGELOG) : sans saut d'horloge, rien ne change (mêmes durées qu'avec l'heure murale) ; l'attente se termine tout de suite si l'heure est déjà synchronisée, 90 s au plus sinon ; le Rust (heure murale, pas d'attente) n'est pas changé ; parité inchangée (sans instant monotone, `st_dg_track_observe` et les essais de parité gardent l'heure murale) | `tests/c_station.c` (`c_horloge`), `station-diag/tests/c_diag.c` (`c_saut_horloge`), `tools/essai_saut_horloge.py` (vraie Station, libfaketime : rouge avant, vert après), `deploy/station/test-heure-unite.py` |

Le hub a ses propres fonctions propres au C : ce sont les routes marquées `c_seul::` dans
`c/rtkc-hub/src/routes_table.c`, listées aussi dans `ROUTES_C_SEUL` de
`c/rtkc-hub/tools/routes_rust.py`.

### OSNMA (Station et hub)

Une fonction qui n'existe pas en Rust n'a pas d'oracle : elle est prouvée par ses propres essais (unitaires, banc, fuzz, ASan/UBSan, valgrind) et déclarée ici. Elle ne change aucune réponse de l'API existante, sauf mention.

| Fonction | Où | Écart déclaré avec le Rust |
| --- | --- | --- |
| **Lecture OSNMA** (lecture seule, désactivée par défaut, aucune commande au récepteur) | Station : `station-osnma/`, `station/src/st_osnma.c`, `GET /api/osnma`, `/api/osnma/settings` ; hub : `src/osnma_hub.c`, `src/routes_osnma.c`, `GET /api/v1/osnma` | Le hub C annonce `osnma` dans `features` de `GET /api/v1/station/status` et accepte la clé `osnma` de la télémétrie ; le hub Rust la refuserait (422), donc la Station n'envoie la clé que si le hub l'annonce. Route déclarée dans `ROUTES_C_SEUL`. |
| **Page OSNMA et blocage OSNMA en option** (désactivé par défaut ; aucune commande au récepteur : seule la copie transmise est filtrée) | Station : page `/vigie/osnma.html` (`station-reseau/vigie/osnma.html`, `osnma.js`, lien depuis Diagnostics › Récepteurs), clé `bloquer` de `osnma.json` et de `GET/POST /api/osnma/settings`, champ `blocking` de chaque chaîne de `GET /api/osnma`, `station/src/st_osnma_bloc.c`, branchement dans `station-chaines/src/st_chaines.c` ; hub : ligne de proposition dans `vigie/signal.js` (aucune route nouvelle) | Aucune route ni réponse du Rust n'est changée : les routes `/api/osnma*` n'existent pas en Rust (404) ; la page est servie par la Station C seule. Les compteurs `osnma_*` de l'état d'une chaîne ne sont pas écrits dans les réponses comparées au Rust. |
