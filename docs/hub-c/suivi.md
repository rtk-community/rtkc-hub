# Hub en C — suivi de la conversion

Tableau de bord de la conversion **totale** du hub Rust en C, décidée par le propriétaire le
20 novembre 2026. Plan : [inventaire.md](inventaire.md), [architecture.md](architecture.md),
[estimation.md](estimation.md) ; règles : [regles-c.md](regles-c.md). Code :
`c/rtkc-hub/`. **Chaque agent met ce fichier à jour dans la PR qui convertit une route.**

États : **à faire** ; **en cours** (code C écrit, banc pas encore à 0 écart) ; **équivalent
prouvé** (le banc passe avec 0 écart sur des scénarios qui couvrent le cas nominal ET les cas
d'erreur). Une route « à faire » répond 501 `not_converted` dans le hub C, et le banc le compte à
part (ni identique ni écart).

## Comment convertir une route (mode d'emploi)

1. Trouver la route dans le tableau ci-dessous et sa fonction Rust (`core::login` →
   `crates/hub/src/api/core.rs`, fonction `login`).
2. Écrire en C la fonction **`mh_h_<module>_<fonction>(mh_ctx *c)`** (nom exact donné par
   `src/routes_table.c`) dans un fichier `src/routes_<module>.c`, et l'ajouter à `HUB_SRC` dans le
   Makefile. Rien d'autre à brancher : la table des routes la référence déjà (référence
   « faible » : tant qu'elle n'existe pas, 501).
3. Reprendre **le SQL mot pour mot** (`mh_q(db, "…", n, valeurs, NULL)`), les mêmes messages,
   la même forme JSON (`mh_resp_json` trie les clés comme serde_json). Corps JSON :
   `mh_body()` (étape 1) reproduit l'extracteur `Json` d'axum, erreurs comprises. Erreurs :
   `mh_api_error` (error.rs) ou `mh_station_error` (station.rs).
4. Écrire un scénario `c/rtkc-hub/banc/scenarios/<nom>.json` : cas nominal, chaque cas
   d'erreur de la fonction Rust, corps mal formés. Voir `banc/README` en tête de `banc.py`.
5. `make check && make normes && make banc RUST=…/backoffice` jusqu'à **0 écart**, puis
   `python3 -I banc/banc.py couverture` pour la colonne « Scénarios ».
6. Mettre à jour ce fichier (état, scénarios, écarts connus) dans la même PR.

Mettre le hub Rust de côté une route à la fois est possible dès l'étape 1 : le frontal envoie
les chemins convertis au hub C et le reste au hub Rust, sur la même base.

## Banc de comparaison (étape 0)

```
cd c/rtkc-hub
make build/mh-backoffice-san                    # hub C avec ASan + UBSan
python3 -I banc/banc.py preparer --rust …/target/debug/backoffice   # PostgreSQL jetable + modèle
python3 -I banc/banc.py comparer --rust … --c build/mh-backoffice-san [-v] [scénarios…]
python3 -I banc/banc.py migrations --rust … --c build/mh-backoffice-san
python3 -I banc/banc.py fond --rust …           # tables que le Rust modifie seul (calibrage)
python3 -I banc/banc.py demarrage --rust … --c build/mh-backoffice-san   # premier démarrage sur base vide
python3 -I banc/banc.py couverture              # requêtes des scénarios par route
make compare ORACLE=…/hub-auth-oracle           # mh_auth, QR code, courriel, JSON, castercfg contre l'oracle
python3 -I banc/banc.py arreter                 # arrête PostgreSQL, supprime /var/tmp/hubc-banc
```

- PostgreSQL 19 jetable sous `/var/tmp/hubc-banc` (initdb en utilisateur `postgres` si on est
  root), boucle locale seulement, mots de passe tirés au hasard (jamais dans Git). `PG_BIN` vaut
  par défaut `/usr/lib/postgresql/19/bin` (paquet `postgresql-19` du dépôt apt.postgresql.org) ;
  une autre version se choisit avec `PG_BIN`.
- Base « modèle » migrée et initialisée **par le hub Rust** ; chaque scénario part de deux copies
  identiques (`CREATE DATABASE … TEMPLATE modele`), un hub sur chacune, même configuration.
- Comparaison par requête : code, en-têtes utiles (`banc/regles.json`), corps JSON comme
  donnée (valeurs aléatoires masquées par règle : `request_id`). Après le scénario : contenu de
  chaque table, trié, horodatages et empreintes aléatoires masqués.
- Le hub C du banc est compilé avec les assainisseurs : un rapport ASan/UBSan/LSan ou un arrêt
  non propre compte comme un écart.
- Contrôle du banc lui-même : le hub Rust comparé à lui-même donne 0 écart.
- Tables modifiées par les tâches de fond du Rust (pas encore converties) : `alerts`,
  `error_reports` (voir `banc/regles.json`, à réduire au fil des étapes 2 et 3).
- Étape 1 et 2 (PR #278) : faux serveur SMTP par hub (`"smtp": true`, courriels comparés),
  faux caster par hub (`"caster": {…}`, `tools/faux_caster.c`, libevent : requêtes POST de chaque
  requête comparées, fichiers du caster comparés octet pour octet), vérification des QR codes
  par l'oracle (`BANC_ORACLE`), texte des réponses JSON comparé octet pour octet quand rien n'y
  est masqué, `${TOTP_DE:secret}`, `capturer_courriel`.

## Socle (étape 0)

| Module Rust | Rôle | C | État | Preuve |
|---|---|---|---|---|
| `bin/backoffice.rs` | programme principal | `src/main.c`, `src/server.c` | **fait** (HTTP, HTTPS, fils de travail, arrêt propre sur SIGTERM/SIGINT) | banc : arrêt propre vérifié à chaque scénario |
| `config.rs` | configuration | `src/config.c` | **fait** (toutes les variables, mêmes défauts et refus) | essais `interrupteur_ferme_ou_refuse` repris |
| `db.rs` (connexion) | PostgreSQL | `src/db.c` | **fait** (groupe borné, requêtes préparées littérales, transactions) | `make sql-check` |
| `db.rs` (migrations) | migrations sqlx | `src/migrate.c` | **fait** (même table `_sqlx_migrations`, SHA-384, verrou consultatif) | `banc.py migrations` : le C migre une base vide, le Rust l'accepte, schéma identique |
| `db.rs` (`bootstrap`, `purge`) | premier démarrage, rétention | `src/bootstrap.c` | **fait** pour le premier démarrage (compte admin, banc, `ssr_config`) : le hub C démarre seul sur une base vide ; purge **faite** (mh-poller depuis l'étape 3d, `src/watch_db.c` ; `hubctl purge` depuis le lot hubctl) | `banc.py demarrage` : 3 configurations, bases identiques, croisement Rust/C, idempotence |
| `api/mod.rs` | routeur, limites, garde du navigateur | `src/router.c`, `src/routes_table.c` (produite par `tools/routes_rust.py`) | **fait** : 270 routes, 404/405/`allow`, 413, Host/Origin/CORS | scénario `socle` |
| `garde.rs`, `clientip.rs` | Host, Origin, mandataires | `src/garde.c`, `dev_admin` dans `src/comptes.c` | **fait** | essais Rust repris ; scénario `socle` ; mode sans connexion (HUB_AUTH=off) pas encore rejoué au banc |
| `error.rs`, `station::StationError` | formats d'erreur | `src/resp.c` | **fait** | scénario `socle` |
| `error::Body`, `axum::Json` | lecture des corps JSON | `src/serde.c` (`mh_body`) | **fait** : messages de serde_json/serde_path_to_error au caractère près, forme liste, champs inconnus | `tests/test_socle.c` (messages relevés sur le Rust), scénario `comptes` (19 corps mal formés), `fuzz_serde` |
| `mapi.rs` | API du caster | `src/mapi.c` (libevent, evhttp) | **fait** : `raw`, `reload`, `drop`, `net`, `sourcetables`, `rtcm` (réponses lues comme serde : champs typés, structures en objet ou en liste) | faux caster du banc ; `tests/test_poller.c`, `fuzz_net` |
| `tls.rs` | AC du hub, certificat 8443 | `src/tls.c`, `src/pem.c`, `src/server.c` | **équivalent prouvé** (28/11/2026) : AC créée dans un dossier neuf, reprise de l'ancienne disposition, refus des états partiels, certificat serveur repris ou réémis, renouvellement toutes les 6 h ; voir « AC du hub et certificat 8443 » | `tools/compare_tls.py` contre `oracle-tls` (le vrai tls.rs) ; `tests/test_tls.c` ; `fuzz_tls` ; banc `"tls": true` |
| `frontal.rs` | surveillance du certificat du frontal public (443) | `src/frontal.c`, `src/frontal_fond.c` (fil lancé par `src/main.c`) | **équivalent prouvé** (29/11/2026) : alertes `frontal:cert:<nom>` et `frontal:down`, mêmes passages (5 min, puis 15 min, puis 6 h), même lecture du certificat ; voir « Frontal public » | `tools/compare_frontal_service.py` (en service, hub Rust et hub C côte à côte) ; `tools/compare_frontal.py` contre `oracle-frontal` (le vrai frontal.rs) ; `tests/test_frontal.c` ; `fuzz_frontal` |
| `state.rs`, `sync.rs`, `lib.rs` | — | sans objet en C | — | |
| WebSocket (`core::ws`) | temps réel | `src/ws.c` (trames, comme tungstenite 0.29), `src/routes_ws.c` (extracteur WebSocketUpgrade d'axum), `src/server.c` (connexions WebSocket et LISTEN hub_events dans le fil réseau) | **fait** ; passerelle des rovers (`rover_ws`) : `src/rover_ws.c` (session dans le fil réseau), `src/rover_gw.c` (tickets, places, noms NTRIP des sessions d'appareil) | scénarios `temps_reel`, `rovers_passerelle` ; `fuzz_ws`, `fuzz_rover_ws`, `test_socle`, `test_poller` |
| `reports.rs` (journal en base) | erreurs du hub en base | `src/journal.c`, `src/log.c` | **fait** au lot C : chaque `mh_error`/`mh_warn` d'un module du hub devient un rapport d'origine « hub » (même requête `reports::record`, fil d'écriture à part, file de 1 000) ; `error_reports` reste une table de fond : chaînes d'erreurs de reqwest et sqlx (`{e:#}`) non reproduites | `test_poller` (module d'un fichier C) ; passage complet du banc avec la table comparée (voir le lot C) |
| `castercfg.rs` | fichiers du caster | `src/castercfg.c` | **fait** (sourcetable.dat, source.auth en SHA-512 crypt, blocklist, rechargement ; au démarrage et par `POST /caster/reload`) ; `vbs::sync` (fichiers de vbsd, `src/vbs.c`) : fait au lot C | fichiers comparés octet pour octet au banc ; `compare_castercfg.py` : 13 036 cas |
| `poller.rs` | tâches de fond | `src/poller.c`, `src/poller_main.c` (programme `mh-poller`, lancé par mh-backoffice : `MH_POLLER`) | **fait** : collecte des sessions (5 s : sessions, trafic, présence des bases, signalements par adresse, `caster:down`, coupure hors tunnel, sondes VBS, suivi des rovers clients `rover_watch::observe` avec `src/rovers.c`), minute (sourcetables, positions 1005, rechargement retenté, bases muettes, agent réseau `fleet::tick`, surveillance automatique `watch::run_once` et ses suites vers le caster, `receivers::check_stalled`, services du hub), 10 s (notifications `alerts::dispatch`), heure (purge `db::purge`, vie privée `db::privacy_check`) — étape 3d ; boucle de 10 s de `rover_events::spawn` (`src/rover_fond.c`) ; boucle VBS de 30 s (`vbs::spawn_coverage`, lot C) | scénarios `collecte`, `poller_vpn_vbs`, `suivi_rovers`, `surveillance`, `fond_purge`, `fond_purge_invalide`, `fond_rovers`, `vbs_couverture`, `rovers_passerelle` ; `compare_rovers.py` (oracle, 94 664 cas), `compare_watch.py` (oracle, 6 000 cas) ; tous les scénarios : le hub C tourne avec son poller |
| `vpn.rs` | tunnel WireGuard | `src/vpn.c` | **fait** (configuration, clés x25519, adresse libre, fichier des pairs, configuration de la base) | scénarios `vpn`, `vpn_desactive`, `poller_vpn_vbs` |
| `rover_watch.rs`, `rovers.rs` | suivi des rovers clients | `src/poller.c` (`rv_observe`), `src/rovers.c` | **fait** (étape 3, #287) | `suivi_rovers`, `collecte`, `temps_reel` (rover_sessions, gga_points, rover_flags comparés) ; `compare_rovers.py` |
| `alerts.rs` (dispatch, notify_owners, Deliveries), `watch.rs`, `fleet.rs` | tâches de fond | `src/notify.c` (webhook et Telegram par evhttp + bufferevent_openssl, courriel par `src/mail.c`), `src/watch.c` (règles) et `src/watch_db.c`, `src/fleet.c` (rapprochement) et `src/fleet_db.c` | **fait** (étape 3d) | `compare_watch.py` (oracle : `diagnose`, `Evidence`, `correlate`, `describe`), scénario `surveillance` (3 passages de la minute, 23 notifications comparées), `fuzz_fleet` |
| `alerts::send_mail` (lettre) | courriel | `src/mail.c` | **fait** : message identique octet pour octet ; envoi par libevent comme `AsyncSmtpTransport::from_url` : `smtp://` en clair, `?tls=opportunistic`/`required` (STARTTLS), `smtps://`, identifiants de l'URL (AUTH PLAIN, sinon LOGIN), nom de l'EHLO ; TLS par bufferevent_openssl (TLS 1.2 au moins, certificat et nom vérifiés) | `compare_mail.py` : 1 779 cas ; faux SMTP du banc (25 scénarios `courriel_smtp_*` : dialogue comparé commande par commande) ; `make essai-smtp-tls` (chemin TLS réussi, C seul) |
| `serde_json` (Value) | JSON des réponses | `src/json.c` | **fait** : écriture de serde_json 1.0.154 (réels de zmij), relecture sans `float_roundtrip` ; lot C : plus court corrigé aux puissances de deux (2^-24 : « 5.960464477539063e-8 ») | `compare_json.py` : 44 160 cas (dont 4 196 puissances de deux et 9 964 réels f32) ; le banc compare le TEXTE des réponses JSON |
| `GET /api/v1/caster/virtual` (points de montage virtuels NEAR, NEAR4, VBS du caster) | pas de route : 404 JSON (`not_found`) ; l'onglet Caster › Points virtuels dit « disponible avec le hub C » | dernier relevé de `GET /adm/api/v1/virtual` du caster C (contrat du caster, `admin-api.md` § 6), fait par mh-poller toutes les 5 s (`src/virtuels.c`, en-tête `Authorization: Basic`) et gardé dans `settings` (clé `caster:virtual`, sans migration) ; caster en 404 → état « absent » ; erreur → dernier relevé réussi gardé avec la raison ; droits de `caster/status` (require_staff) | **route propre au C, voulue** (décision du 02/12/2026 : aucune fonction nouvelle en Rust). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; le banc ne compare ni la route ni la ligne `caster:virtual` de `settings` (`banc/regles.json`, `lignes_comparees`). Essais : `tests/test_virtuels.c`, `tests/test_socle.c` (`routeur`), `fuzz_virtuels`, `scripts/test-hub-near.cjs` (avec `HUB_C=` : vrai hub C) |
| `axum::extract::Query` | chaîne de requête | `src/query.c` | **fait** (champs facultatifs texte, booléen, entier) | scénario `bases_lecture`, `fuzz_query` |

### Écarts connus du socle (voulus, « C plus strict » ou propres au C)

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| Route pas encore convertie | sa réponse | 501 `not_converted` | conversion en cours ; compté à part par le banc |
| Connexion inactive | gardée sans limite (hyper) | fermée après 300 s | borne mémoire |
| Plus de 4 096 connexions | acceptées | refusées | borne mémoire |
| Analyseur HTTP | hyper | `src/http.c` maison (llhttp, prévu, n'est pas empaqueté dans Ubuntu 24.04) | strict, borné, fuzzé |
| Corps en morceaux mal formé (taille illisible, fin de ligne « LF seul », fin de morceau fausse) ou remorques de plus de 16 Kio | 400 écrit par la route (`Failed to buffer the request body`), ou la réponse ordinaire d'une route qui ne lit pas son corps | 400 du protocole, sans corps, connexion fermée | même refus, forme différente ; le hub C lit le corps avant d'appeler la route (audit de décembre 2026) |
| Ligne de taille d'un morceau (extensions comprises) de plus de 1 024 octets | acceptée jusqu'à 16 Kio d'extensions en tout | 400 | borne ; aucun client du hub n'envoie d'extension de morceau |
| `Transfer-Encoding: chunked` avec un `Content-Length` au-delà de la limite | `Content-Length` ignoré, corps lu en morceaux | 413 | C plus strict (forme des attaques par contrebande de requête) ; relevé par l'audit de décembre 2026, antérieur à lui |
| Dépôt volumineux refusé avant la lecture du corps (compte ou jeton absent), corps pas encore reçu en entier | réponse puis connexion fermée | réponse, puis le reste est lu et jeté pendant 2 s au plus, puis connexion fermée | la réponse arrive au client même s'il envoie encore |
| `GET /vendor/echarts/{*name}`, `GET /geo/{*name}` (carte de couverture VBS) | pas de route : 404 sans corps ; la page garde l'ancienne carte | ECharts et fonds de carte servis (`src/statics_carte.c`, `src/routes_static.c`) : liste fermée (5 fichiers d'ECharts, `geo/index.json` et les fichiers qu'il nomme), lus au démarrage depuis `MH_STATIC_DIR` et contrôlés par taille et SHA-256 ; tout autre nom → 404 ; gardés une semaine | **route propre au C, voulue** (décision du 02/12/2026 : aucune fonction nouvelle en Rust). Hors de `toutes()` : `ROUTES_C_SEUL` de `tools/routes_rust.py`, ajoutées à la fin de `routes_table.c` ; aucune étape du banc ne les compare. Essais : `tests/test_carte.c`, `tests/test_socle.c` (`routeur`), `scripts/test-hub-vbs-carte.cjs` avec `HUB_C=` |
| `GET /api/v1/maintenance/windows`, `POST /api/v1/maintenance/windows`, `POST /api/v1/maintenance/windows/{id}/cancel` (fenêtres de maintenance déclarées : mise à jour du routeur UniFi…) | pas de route : 404 JSON (`not_found`) ; la déclaration se fait par `deploy/maintenance-fenetre.sh` | **fermées par défaut** : sans `MH_MAINTENANCE_DIR` (chemin absolu), 403 `feature_disabled` après le contrôle du compte. Ouvertes : fichier `$MH_MAINTENANCE_DIR/fenetres.jsonl` (`src/fenetres.c`, `src/routes_maintenance.c`), le même que le script et les relevés du banc d'endurance (`deploy/endurance/fenetres.py`), une ligne JSON par déclaration ou annulation, jamais réécrite, au format du script octet pour octet ; ajout sous `flock` (attente de 10 s au plus, comme `flock -w 10`), `fsync`, fichier 0644, dossier 0755 créé s'il manque. Mêmes règles que le script et le relevé (début au plus tôt 10 min avant, fin après le début, 12 h au plus, motif de 200 caractères sans contrôle, `"`, `\`, U+2028 ni U+2029) ; liste : personnel (`require_staff`), états `a_venir`, `en_cours`, `finie`, `annulee` (annulation avant le début : `annulee` ; pendant : fin à l'annulation) ; déclaration et annulation : administrateur ; 404 id inconnu, 409 déjà annulée. Aucune table, aucune migration | **routes propres au C, voulues** (décision du 02/12/2026 : aucune fonction nouvelle en Rust). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; le banc ne les compare pas (fermées : `MH_MAINTENANCE_DIR` absent de l'environnement du banc). Écart de lecture : une ligne en UTF-8 invalide est ignorée seule par le hub C, alors que `fenetres.py` ne lit alors plus aucune fenêtre du fichier (aucun des deux écrivains n'en produit). Essais : `tests/test_fenetres.c`, `tests/test_socle.c` (`routeur`) ; gestionnaires non essayés de bout en bout (base, compte) |
| Mot de passe généré du compte « admin » au premier démarrage (sans `ADMIN_PASSWORD`) | affiché une fois sur la sortie d'erreur, donc dans le journal du conteneur | écrit dans un fichier privé (0600, `HUB_ADMIN_PASSWORD_FILE`, par défaut `<HUB_TLS_DIR>/admin-premier-mot-de-passe`), jamais affiché ni journalisé ; le journal ne donne que le chemin ; fichier effacé à la première connexion réussie de « admin » ; fichier impossible à écrire : le hub refuse de démarrer et ne crée aucun compte (`src/premier_mdp.c`, `src/bootstrap.c`) | **écart voulu** : audit de conservation, écart G3, décision D5 du propriétaire du 08/12/2026 (aucun identifiant dans les journaux) ; prouvé par `make essai-premier-mdp`. **Attention** : un fichier qui existe déjà à l'endroit désigné par `HUB_ADMIN_PASSWORD_FILE` est remplacé au premier démarrage, puis effacé à la première connexion : ne jamais y désigner un fichier à garder |
| Identifiants dans les journaux et les alertes (connexion, comptes, pare-feu de l'hôte, appairage, source hors tunnel) | adresse IP entière, nom du compte et texte tapé dans le champ « identifiant » (qui peut être un mot de passe) écrits dans le journal, dans `alerts` (clé et message), dans `error_reports` et dans les courriels d'alerte | adresse abrégée (`198.51.100.x` ; IPv6 : 48 premiers bits, `2001:db8:1234::x`), « compte n° N », « compte inconnu » pour un texte qui n'est le nom d'aucun compte (`mh_ip_tronquee` dans `src/garde.c` ; `src/routes_comptes.c`, `routes_users.c`, `hubctl.c`, `routes_host.c`, `routes_pairing.c`, `routes_maintenance.c`, `poller.c`). Les clés des alertes changent avec : `securite:connexion:ip:198.51.100.x`, `securite:connexion:compte:<numéro>` ou `:inconnu`, `securite:leurre:<abrégée>`, `securite:admin-nouvelle-adresse:<numéro>:<abrégée>:<milliseconde>`, `securite:pare-feu:<type>:<abrégée>:<heure>`. Conséquence : tant qu'une alerte reste ouverte, une rafale, un identifiant piège ou un événement du pare-feu venu d'une autre adresse du même réseau /24 (ou /48) ne lève pas de seconde alerte, et tous les noms qui ne sont le nom d'aucun compte partagent l'alerte « compte inconnu » (le verrouillage, lui, reste compté par adresse entière et par nom tapé, en mémoire). L'alerte « administrateur depuis une adresse jamais vue » fait exception : sa clé porte l'instant, pour qu'une seconde adresse nouvelle du même réseau lève bien sa propre alerte, comme dans le Rust (sur un réseau local, toutes les adresses sont dans le même /24). L'adresse entière reste dans `login_seen`, `user_sessions` et `pairing_requests` (affichées dans le back-office, purgées à part) ; les compteurs de verrouillage en mémoire gardent l'adresse et le nom. Le courriel « mot de passe oublié » envoyé au titulaire du compte garde son nom et l'adresse du demandeur. Sans connexion (`HUB_AUTH=off`), l'auteur d'une action est « le compte n° 0 ». Le nom d'une Station (appairage) et le mot piège de la liste des leurres (« root »…) restent écrits : ce ne sont ni des comptes ni un texte libre | **écart voulu** : audit de conservation, écarts G2 et M8, décision D4 du propriétaire du 08/12/2026 ; prouvé par `make essai-journaux-d4`. Le banc et le rejeu des essais Rust ne masquent rien : ils réécrivent ce que le Rust a écrit (tables `alerts` et `station_events`, alertes reprises par l'API, courriels d'alerte) selon la règle D4, par un calcul indépendant de celui du C (`banc/d4.py`, contrôlé par `banc/essai_d4.py` dans `make banc-controle`), puis exigent l'égalité stricte avec le C. Seule chose qui ne se compare plus : le découpage des lignes codées d'un courriel d'alerte dont le texte a été réécrit (le texte n'a plus la même longueur) ; le codage des courriels reste comparé par `tools/compare_mail.py` et par les autres courriels. Dans `tools/verif_essais.py`, trois attentes de `securite_comptes` dépendent du côté : clé de la rafale par compte (nom pour le Rust, numéro pour le C), adresse citée par l'alerte (entière pour le Rust ; abrégée et jamais entière pour le C) |
| `GET`/`PUT /api/v1/stats/corrections-age/settings` (âge des corrections vu par les rovers ; réglage dans Système › Serveur › Conservation) ; champs `corr_age_median_s`, `corr_age_samples`, `corr_age_daily` de `GET /api/v1/stats/bases/{mp}` et `corr_age_median_s`, `corr_age_samples` de `GET /api/v1/vbs/stats` | pas de route : 404 ; le réglage affiche « Disponible avec le hub C » ; les deux réponses n'ont pas ces champs | réglage éteint par défaut (table `settings`, clé `bases:age_corrections`) ; allumé : médiane sur 24 h de `gga_points.diff_age` (champ 13 des GGA, déjà gardé une journée), par point de montage servi pour une base, par session sur le point de montage du VBS ; relevé horaire par mh-poller (heures complètes encore entières, table `corr_age_hourly`, migration 0141), gardé au plafond de conservation (182 jours au plus) ; éteindre vide la table (`src/age_corrections.c`, `src/routes_age_corrections.c`, `src/watch_db.c`) | propre au C (`ROUTES_C_SEUL`), données de la maquette Vigie, chantier 11 ; éteint, les deux réponses restent celles du Rust et la table reste vide (le banc compare donc toujours les mêmes réponses et les mêmes tables) ; essais : `tests/test_age_corrections.c`, `fuzz_age_corrections`, `make essai-age-corrections`, ligne `corr_age_hourly` de `make essai-conservation` |
| `GET`/`PUT /api/v1/vbs/vigie/settings`, `GET /api/v1/vbs/vigie/cells`, `GET /api/v1/vbs/vigie/rovers` (vigie du VBS : décision de vbsd par cellule, distance de chaque rover au centre de sa cellule, cause du repli ; réglage dans Système › Serveur › Conservation) | pas de route : 404 ; le réglage affiche « Disponible avec le hub C » | réglage éteint par défaut (table `settings`, clé `vbs:vigie`) : éteint, `cells` répond 403 `feature_disabled` et vbsd n'est jamais lancé. Allumé : cellules de `vbs_coverage` (déjà calculées par mh-poller) et cellule de chaque rover ouvert sur le point de montage du VBS, par `vbsd --decide` à la position de sa dernière GGA (32 appels et 8 s au plus par requête ; au-delà, rovers comptés « non décidés »), fusionnées par nom ; rovers servis ou repliés comptés par cellule ; `running` toujours null avec sa raison (état en marche seulement dans le journal de vbsd, non lu) ; `rovers` : cellule, règle et distance horizontale (km, GRS80, plan local) entre la dernière GGA et le centre rendu par vbsd, médiane et maximum des rovers servis, distances rendues à 0,1 km près (RGPD, pour ne pas aider à situer un rover), réserve de 300 m près des frontières (hystérésis de vbsd par défaut, non lue) ; aucune position de rover dans la réponse. `fallback` de chaque rover non servi : cause déduite dans l'ordre pas de position, fenêtre du caster (`vbs_min_km`/`vbs_max_km` du bloc « vbs: », `VBS_CASTER_VBS_FILE`, par défaut `/etc/rtkc/caster-vbs.yaml`, monté en lecture seule), vbsd injoignable (« GET / » vers l'hôte et le port du bloc, 1 s, gardé 30 s, seulement s'il y a un rover replié), règle de `vbsd --decide`, cellule servable mais rover non servi ; comptes par cause et par règle ; limites écrites dans `fallback_limits`. Cache en mémoire seulement (256 décisions, 300 s, clé = position passée à vbsd, invalidé quand base_cache.json, coordinates.json ou `VBS_TILES` changent) ; éteindre l'efface (`src/vbs_vigie.c`, `src/routes_vbs_vigie.c`) | propre au C (`ROUTES_C_SEUL`), données de la maquette Vigie, chantier 19, écrit en salle blanche d'après la fiche d'interface de vbsd ; éteint, le banc compare toujours les mêmes réponses ; essais : `tests/test_vbs_vigie.c`, `fuzz_vbs_vigie`, `make essai-vbs-vigie` (faux vbsd écrit d'après la fiche) |
| Durée de conservation des données à identifiant (adresses IP, comptes, appairages, modération, alertes non résolues) | `login_seen`, `user_sessions`, `ip_blocks`, `decipede_seen`, `pairing_requests` et `moderation_log` jamais purgées ; une alerte jamais résolue gardée sans fin ; `RETENTION_DAYS` sans plafond (4 × `RETENTION_DAYS` pour les tables longues) ; aucun réglage dans le back-office (`/api/v1/conservation` : 404) | ces six tables purgées au-delà de 182 jours (blocage actif, appairage en cours gardés), alertes non résolues ouvertes depuis plus de 182 jours effacées (ou plus que la durée réglée, mais 30 jours au moins : décision du propriétaire du 10/12/2026) (rouvertes au passage suivant si la condition dure), `RETENTION_DAYS` > 182 ramené à 182 avec un avertissement, durées longues plafonnées à 182 ; réglage de 1 à 182 jours dans le back-office, onglet « Conservation » (`src/conservation.c`, `src/conservation_db.c`, `src/watch_db.c`, `src/routes_conservation.c`) | **écart voulu** : audit de conservation, écarts G1, G2 (fin) et G10, décision D1 du propriétaire du 08/12/2026 (6 mois au plus, borne stricte de 182 jours) ; prouvé par `make essai-conservation`. Le banc ne masque rien : il retire du côté Rust les lignes et les alertes que le C devait effacer, par un calcul indépendant (`banc/conservation.py`, contrôlé par `banc/essai_conservation_banc.py` dans `make banc-controle`), puis exige l'égalité stricte avec le C ; le réglage du back-office n'existe pas côté Rust (la page affiche « Disponible avec le hub C ») |
| `GET`/`PUT /api/v1/vbs/journal/settings` (durée du journal de vbsd, qui contient la position des rovers) | 404 ; le journal de vbsd va dans le journal Docker (10 Mo × 5, sans limite de durée) | réglage `vbs:journal` `{enabled, days}` (désactivé par défaut, AGENTS.md § 5 ; 1 à 182 jours une fois activé, 7 proposés ; le désactiver efface tout), journalisé avec le rappel de la politique de confidentialité ; `journal.conf` écrit atomiquement dans `VBS_CONFIG_DIR` et remis d'accord au démarrage ; inventaire du dossier `VBS_JOURNAL_DIR` (nombre, octets, dates, jamais le contenu) ; purge faite par le conteneur de vbsd (`deploy/vbsd/journal.sh`) (`src/vbs_journal.c`, `src/routes_vbs_journal.c`) | **écart voulu**, propre au hub C (`ROUTES_C_SEUL`) : AGENTS.md § 5 (RGPD) ; prouvé par `make essai-vbs-journal` (purge réelle du conteneur lancée sur ce que le hub écrit), `make essai-journal-conteneur`, `make vbs-journal-unitaire` ; la page affiche « Disponible avec le hub C » côté Rust |
| `GET`/`PUT /api/v1/vbs/zones/settings` (forme et surface des tuiles de vbsd par zone, `--zones`) | 404 ; une seule grille (`VBS_TILES`), `vbsd --decide` sans `--zones` | réglage `vbs:zones` `{enabled, zones}` éteint par défaut, journalisé ; zones validées avec les règles de la fiche d'interface ; `zones.txt` écrit atomiquement dans `VBS_CONFIG_DIR`, effacé à l'extinction, remis d'accord au démarrage ; `vbsd --decide` reçoit `--zones` sur la copie en service déposée par le conteneur de vbsd (seulement si elle existe) ; noms de tuiles de zone lus par la vigie (`src/vbs_zones.c`, `src/routes_vbs_zones.c`, `src/vbs.c` : `mh_vbs_zones_en_service`) | **écart voulu**, propre au hub C (`ROUTES_C_SEUL`) ; sans copie en service, `vbsd --decide` est lancé exactement comme par le Rust (banc inchangé) ; prouvé par `make essai-vbs-zones`, `make essai-zones-conteneur`, `make vbs-zones-unitaire` |
| `GET /polices/{*name}` (police des titres de la charte, `BricolageGrotesque-variable.ttf`, et sa licence `OFL-BricolageGrotesque.txt`) | pas de route : 404 ; la page garde la police du système | fichiers de `crates/charte/polices/` lus au démarrage à côté de `MH_CHARTE_CSS` (absents : démarrage refusé, comme les autres fichiers statiques) ; deux noms seulement, tout autre nom 404 ; `font/ttf`, `cache-control: public, max-age=31536000` (`src/routes_static.c`) ; politique du back-office : `font-src 'self'` en plus (`src/csp.c`) | **route propre au C, voulue** (aucune ligne de Rust). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; hors de la liste des fichiers comparés par `verif_csp.py` et le banc ; `make verif-csp` vérifie la police servie, le 404 du Rust, l’absence de toute autre police et la politique ; `scripts/test-hub-csp.cjs` : police d’un autre serveur refusée (`font-src`) |
| Alerte critique `hub:qc_stalled` (« le service QC n'écrit plus de résultats depuis 5 min ») quand le contrôle qualité n'a encore rien écrit (table `stream_qc` vide) | levée tout de suite, dès qu'une base surveillée existe et qu'une base est vivante (`poller.rs`, `check_hub_services`) : fausse alerte critique sur un hub tout neuf | levée seulement après 5 minutes dans cet état (`src/poller.c`, `mh_qc_stalled`, délai en mémoire). Le reste de la règle est celui du Rust : bases « surveillées » et « vivantes » comptées séparément (une base en quarantaine ou archivée qui émet compte comme vivante), dernier résultat plus vieux que 300 s | **écart voulu** : issue #163, décision du propriétaire du 08/12/2026 ; déclaré dans `banc/regles.json` (`ecarts_voulus`, filtre limité au cas « `stream_qc` vide ») ; prouvé par `tests/test_qc_demarrage.c` (`make check`, `make valgrind`) |
| `GET /api/v1/bascule/controle`, `PUT /api/v1/bascule/controle` (réglages de l'outil de contrôle de bascule `deploy/bascule/controle-bascule.sh`) | pas de route : 404 JSON (`not_found`) ; le fichier `reglages.conf` s'écrit à la main | **fermées par défaut** : sans `MH_BASCULE_DIR` (chemin absolu), 403 `feature_disabled` après le contrôle du compte. Ouvertes : fichier `$MH_BASCULE_DIR/reglages.conf` (`src/bascule.c`, `src/routes_bascule.c`), lu avec les mêmes règles que le script (4 096 octets au plus, clés connues seulement, bornes, pas de zéro de tête) ; écriture atomique (fichier temporaire `O_EXCL`, `fsync`, `rename`, 0600, dossier 0700) ; lecture : personnel, avec la liste des relevés et leur péremption (borne stricte, 6 mois au plus) ; enregistrement : administrateur ; 409 si le fichier en place est illisible. Les routes ne lancent rien : ni relevé, ni purge, ni migration. Aucune table, aucune migration | **routes propres au C, voulues** (aucune fonction nouvelle en Rust). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; le banc ne les compare pas (fermées : `MH_BASCULE_DIR` absent de l'environnement du banc). Essais : `tests/test_bascule.c` (dont l'essai croisé hub C / script), `tools/essai_bascule.py` (`make essai-bascule`, de bout en bout avec base et comptes), `fuzz/fuzz_bascule.c`, `scripts/test-hub-bascule-ui.cjs` |
| `GET /api/v1/roles`, `POST /api/v1/users/{id}/remind` (page Comptes et droits : tableau des droits par rôle, « Lui rappeler » d'activer la double vérification) | pas de route : 404 JSON (`not_found`) | `GET /roles` : tout compte connecté, tableau fixe de `src/roles.c` (9 droits ; `all`, `own`, `none` par rôle ; libellés français et anglais ; rôle du demandeur dans `your_role`). `POST /users/{id}/remind` : administrateur humain ; compte humain actif seulement (404 sinon), 409 si la double vérification est déjà active, sans adresse de courriel, déjà rappelé depuis moins de 24 h, ou courriel non réglé (`SMTP_URL`, `SMTP_FROM`) ; courriel sans lien ni nom de compte (`mh_rappel_mfa_courriel`) ; envoi noté dans `moderation_log` (action `mfa_reminder`, purgée avec les identifiants) ; journal du hub en numéros de compte (D4). Aucune table, aucune migration | **routes propres au C, voulues** (aucune fonction nouvelle en Rust). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; aucun scénario du banc ne les appelle. Essais : `tests/test_roles.c`, `tools/essai_roles.py` (`make essai-roles` : chaque ligne du tableau confrontée aux vraies routes avec un compte de chaque rôle, rappel reçu par un faux serveur de courriel) |
| `GET /api/v1/legal`, `PUT /api/v1/legal/fields`, `GET`/`PUT /api/v1/legal/{kind}`, `POST /api/v1/legal/{kind}/publish`, `GET /api/v1/legal/{kind}/public` (éditeur des textes légaux, Système › Textes légaux) | pas de route : 404 JSON (`not_found`) | modèles et cases fixes (`src/legal.c` : 5 documents `mentions`, `conditions`, `confidentialite`, `licence`, `cookies`, en `fr` et `en` ; 12 cases dont 2 remplies par le hub : `conservation_jours` = plafond de conservation, `nom_du_hub` = `HUB_TOTP_ISSUER`). Lecture : personnel ; écriture : administrateur humain ; publication : administrateur, double vérification si `MFA_POLICY=required`, 409 tant qu’une case manque. Contrôles : texte de 64 Kio au plus, UTF-8, sans « < » ni caractère de contrôle ; valeur d’une case sur une ligne, 300 octets au plus, sans « < » ni « {{ » ; HTML produit sans image, liens `https:`, `http:`, `mailto:` ou `#` seulement. Page publique sans compte : version publiée seulement (404 sinon), un brouillon changé ne la touche pas. Table `settings` (clés `legal:fields`, `legal:text:<kind>:<lang>`), aucune migration ; changements notés dans `moderation_log` (`legal_fields`, `legal_draft`, `legal_published`), journal en numéros de compte (D4) | **routes propres au C, voulues** (aucune fonction nouvelle en Rust). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; aucun scénario du banc ne les appelle. Essais : `tests/test_legal.c`, `tools/essai_legal.py` (`make essai-legal`), `fuzz/fuzz_legal.c` |
| `GET /api/v1/bascule/assistant`, `PUT /api/v1/bascule/assistant` (assistant de la machine de secours, Système › Secours) | pas de route : 404 JSON (`not_found`) | réponses gardées dans `settings` (clé `bascule:assistant`, sans migration) : `standby_host` et `device_host` (nom ou adresse IP, sans port), `location` (`meme_hebergeur`, `autre_hebergeur`, `autre_pays`), `isolation` (`boitier`, `hebergeur`, `aucun`), `device_outlet` (1 à 16), `failure_seconds` (30 à 300, bornes de `deploy/failover/configuration.py`) ; relecture (`reviewed`) effacée par tout changement. Vue : six étapes (`done`, `current`, `todo`, `outside` pour l’essai, qui se fait sur les machines), copie des données lue dans `FAILOVER_STATUS_FILE` (`mh_redundancy_status`), `observation_max_seconds` 7,5, fragment `controller_proposal` (`enabled` toujours `false`), `automatic_failover` toujours `false`. Lecture : personnel ; réglage : administrateur humain ; changements notés dans `moderation_log` (`bascule_assistant`). Ni bascule, ni isolement, ni essai, ni écriture de `deploy/failover` ou de `MH_BASCULE_DIR` (`src/secours.c`, `src/routes_secours.c`) | **routes propres au C, voulues** (aucune fonction nouvelle en Rust ; AGENTS.md § 5 : bascule réelle désactivée par défaut). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; aucun scénario du banc ne les appelle. Essais : `tests/test_secours.c`, `tools/essai_secours.py` (`make essai-secours` : rapport du contrôleur écrit par l’essai, `failover_requests` reste vide), `fuzz/fuzz_secours.c` |
| `GET`/`PUT`/`POST /api/v1/host/scheduled`, `DELETE /api/v1/host/scheduled/{id}` (actions de l’agent hôte planifiées dans une fenêtre de maintenance : « Installer cette nuit », nettoyage, redémarrage) ; appel `mh_planif_livrer` dans `POST /api/v1/host/report` | pas de route : 404 JSON (`not_found`) ; `POST /host/report` inchangé | **désactivé par défaut** (table `settings`, clé `hote:planification`, sans migration ; réglage d’un administrateur humain, double vérification pour l’activer, journalisé ; le désactiver efface les actions planifiées). Planification (administrateur humain, double vérification) : action `hub-update`, `prune` ou `reboot`, une par sorte, fenêtre `MH_MAINTENANCE_DIR` à venir et non annulée, `HOST_AGENT_TOKEN` réglé ; `hub-update` seulement si le dernier relevé de l’agent porte `updates.hub_signature = "valid"` (signature vérifiée par l’agent), revérifié à la transmission. Au relevé de l’agent : réglage absent ou désactivé, une lecture de `settings` et rien d’autre ; sinon la première action dont la fenêtre est en cours est écrite dans `host_state.request` (`requested_by` = `planification`), une seule à la fois et pas si une demande attend déjà ; une seule fois : lecture du réglage, sortie de l’action et écriture de la demande dans une même transaction, sous un verrou propre au réglage (`pg_advisory_xact_lock`), aussi pris par les routes qui le changent — relevés simultanés : une seule transmission (essai : 16 relevés pendant que la ligne est tenue) ; fenêtre annulée, finie ou disparue : abandon. Tout est noté dans `moderation_log` (`host_schedule_enabled`, `_disabled`, `_planned`, `_removed`, `_delivered`, `_missed`), purgé avec les identifiants (182 jours au plus) ; journal en numéros de compte | **routes propres au C, voulues** (aucune fonction nouvelle en Rust). `ROUTES_C_SEUL` de `tools/routes_rust.py` ; le banc ne règle pas `hote:planification` : son `POST /host/report` reste identique au Rust. Essais : `tests/test_planif.c`, `tools/essai_planif.py` (`make essai-planif` : relevés de l’agent envoyés par l’essai, rien n’est exécuté), `fuzz/fuzz_planif.c` |
| `GET /api/v1/caster/settings` (réglages du caster vus du hub : ports, choix recommandé et différence, fichiers écrits, heure de la dernière régénération de la sourcetable) | pas de route : 404 JSON (`not_found`) | lecture seule, rien d’écrit ni gardé ; mêmes droits que `GET /caster/status` (require_staff). Réglages = variables d’environnement du hub (`CASTER_AUTH_HASH`, recommandé `sha512` ; `CASTER_PORT`, `CASTER_ADM_PORT`, `HUB_PUBLIC_CASTER_HOST`/`_PORT`) avec leur source (`env` ou `default`) : pas de `PUT`, la différence dit quelle variable changer. `sourcetable_at` = date de modification de `sourcetable.dat` (réécrit seulement si son contenu change). Les ports d’écoute, le chiffrement et le certificat du caster ne sont pas connus du hub (configuration du caster) | **route propre au C, voulue**. `ROUTES_C_SEUL` de `tools/routes_rust.py` ; `/caster/status` inchangé (parité avec le Rust). Essais : `tests/test_castreg.c`, `tools/essai_castreg.py` (`make essai-castreg`) ; pas de fuzz : aucune entrée extérieure lue |
| `GET /api/v1/rovers/motion`, `GET`/`PUT /api/v1/rovers/motion/settings`, `GET`/`PUT /api/v1/rovers/kinds/rules`, `GET /api/v1/rovers/export.csv` (mouvement, milieu et type deviné des rovers ; réglage « Deviner le type des rovers » dans Système › Serveur › Conservation) | pas de route : 404 (400 pour `/rovers/motion` et `/rovers/export.csv`, pris pour `/rovers/{id}`) ; le réglage affiche « Disponible avec le hub C » | réglage éteint par défaut (table `settings`, clé `rovers:mouvement`) ; allumé, calcul à la lecture pour les sessions en cours : vitesse (`rover_sessions.speed_ms`), cap (deux derniers `gga_points`, 180 s au plus, 5 m au moins), altitude, milieu (fonds `geo/monde.json` puis `geo/pays/<id>.json` près des côtes ; « air » pour un drone), type par règles (clé `rovers:types:regles`, 16 au plus, 8 par défaut) ; export CSV sans IP ni logiciel, position à 0,1°, réglage allumé seulement (éteint : 409) ; rien n'est gardé, aucune migration (`src/rover_type.c`, `src/routes_rovers_mouvement.c`) | propre au C (`ROUTES_C_SEUL`), données de la maquette Vigie, chantier 15 ; rien n'est écrit hors de `settings` (le banc compare toujours les mêmes tables) ; `kind_declared` toujours `null` (`agl_m` : ligne suivante) ; essais : `tests/test_rover_type.c` (avec les vrais fonds de carte), `fuzz_rover_type`, `make essai-rovers-mouvement` |
| `GET`/`PUT /api/v1/rovers/agl/settings` et champs `agl_m`, `agl_ground_m`, `agl_reason` de `GET /api/v1/rovers/motion` (hauteur des rovers au-dessus du sol d'après les tuiles SRTM ; réglage « Hauteur des rovers au-dessus du sol » dans Système › Serveur › Conservation) | pas de route : 404 ; le réglage affiche « Disponible avec le hub C » ; le hub Rust n'a pas non plus `/rovers/motion` | réglage éteint par défaut (table `settings`, clé `rovers:agl`), qui ne vaut que si le mouvement est allumé ; tuiles `.hgt` (SRTM1 ou SRTM3) du dossier `MH_SRTM_DIR` (chemin absolu, réglé sur la machine), installées à la main par `deploy/srtm/installer-tuiles.py` ; calcul à la lecture : altitude GGA moins le sol interpolé (bilinéaire), tous deux au-dessus du géoïde ; sans valeur sûre, `agl_m` nul et une raison (`eteint`, `dossier_absent`, `tuile_absente`, `tuile_illisible`, `point_vide`, `valeur_hors_bornes`, `pas_d_altitude`, `pas_de_position`, `cote_incertaine`) ; lecture bornée par `pread`, 16 tuiles ouvertes au plus, aucune donnée gardée (`src/srtm.c`, `src/routes_rovers_mouvement.c`) | propre au C (`ROUTES_C_SEUL`) ; rien n'est écrit hors de `settings`, aucune migration ; essais : `tests/test_srtm.c` (extrait d'une vraie tuile SRTM et cas synthétiques), `fuzz_srtm`, `tools/essai_rovers_agl.py`, `deploy/srtm/test_installer_tuiles.py`, `scripts/test-hub-agl-ui.cjs` ; limites et sources : [srtm.md](srtm.md) |
| En-têtes de protection du navigateur sur **toute** réponse (audit extérieur F-09) : `x-content-type-options`, `x-frame-options`, `referrer-policy` et politique de sécurité de contenu (`content-security-policy-report-only` par défaut, `content-security-policy` avec `MH_CSP_MODE=bloquant`) | aucun (le Rust n'est pas modifié) | posés (`src/csp.c`) ; les pages et les fichiers restent identiques octet pour octet ; rien sur le 101 d'une WebSocket ; valeur inconnue de `MH_CSP_MODE` : démarrage refusé | F-09 corrigée dans le hub C seulement (aucune fonction nouvelle en Rust). Le banc ne compare pas ces en-têtes (`entetes_compares`) ; `make verif-csp` les vérifie des deux côtés. Détail : [csp-hub-c.md](../securite/csp-hub-c.md) |
| `GET /api/v1/security/csp`, `PUT /api/v1/security/csp`, `POST /api/v1/security/csp-reports` (réglage du mode de la politique de sécurité de contenu et relevé des violations ; onglet Système › Serveur › Sécurité) | pas de route : 404 ; l'onglet affiche « Disponible avec le hub C » | mode « rapport seulement » ou « bloquant » réglé à chaud par un administrateur (table `settings`, clé `securite:csp`, sans migration) ; relevé des violations réduit à un compte par jour sans adresse ni identifiant, gardé 182 jours (jamais 183, décision D1 du 08/12/2026), purge à borne stricte (`src/routes_securite.c`, `src/csp_releve.c`) | propre au C (`ROUTES_C_SEUL`) ; le Rust ne pose aucune politique ; `docs/securite/csp-hub-c.md` § 5 |
| `GET /api/v1/bases-live` (bases qui diffusent maintenant ; données des maquettes Vigie, chantier 1) | pas de route : 404 JSON (`not_found`) | instantané demandé au caster à chaque appel (`GET /adm/api/v1/livesources` : une source « RUNNING » sur un nœud compte comme diffusant) : `caster_up`, `bases_total` (bases non archivées), `bases_live`, `bases_silent`, et pour chaque base `live` et `silent_s` (secondes depuis `last_seen_at`) ; filtres `live` et `origin` ; caster injoignable ou réponse illisible : `null`, rien de deviné ; rien n'est écrit (`src/bases_live.c`, `src/routes_bases_live.c`) | propre au C (`ROUTES_C_SEUL`) ; prouvé par `make essai-bases-vigie`, `test-bases-live`, `fuzz_bases_live` |
| `GET /api/v1/bases/{mp}/events`, `GET`/`PUT /api/v1/bases-settings` (journal des bases et auteur de la validation de position ; chantier 13) | pas de route : 404 JSON (`not_found`) | journal d'une base rassemblé à la lecture (changements d'état et de position de `station_events`, alertes de la base, journal de modération, levés absolus) ; avec le réglage « Journal des bases » (`bases:vigie`, désactivé par défaut, admin), le hub C note en plus dans `base_journal` qui a changé l'état, la position ou adopté un levé ; `reference_validation.by` dit qui a validé la dernière position ; désactiver efface `base_journal` (compte rendu `erased`), le changement est journalisé (`moderation_log` `bases_settings`) ; purge au plafond de conservation (≤ 182 jours) (`src/bases_reglages.c`, `src/bases_journal.c`, `src/routes_bases_journal.c`, migration 0120) | propre au C (`ROUTES_C_SEUL`) ; table vide côté Rust et côté C tant que le réglage est éteint ; prouvé par `make essai-bases-vigie`, `test-bases-reglages`, `fuzz_bases_reglages`, `tools/essai_conservation.py` |
| `GET /api/v1/bases-extras`, `PUT /api/v1/bases/{mp}/situation` (situation de l'antenne ; chantier 9) | pas de route : 404 JSON (`not_found`) | situation de l'antenne saisie à la main, liste fermée (`roof`, `ground_mast`, `pylon`, `coast`, `mountain`, `offshore`, `mobile` ; `null` efface), par le propriétaire de la base ou l'équipe ; `bases-extras` rend pour chaque base non archivée `situation` et `situation_at`, et les comptes `by_situation` (avec `unset`) ; filtres `situation` (code ou `unset`) et `origin` ; un propriétaire ne voit que ses bases ; changement noté au journal des bases s'il est activé ; aucune donnée personnelle (`src/bases_situation.c`, `src/routes_bases_extras.c`, migration 0121) | propre au C (`ROUTES_C_SEUL`) ; table vide côté Rust ; prouvé par `make essai-bases-vigie`, `test-bases-situation`, `fuzz_bases_situation` |
| `GET /api/v1/bases-extras` : `ellipsoidal_height_m`, filtres `alt_min`, `alt_max` (hauteur des bases ; chantier 7) | pas de route : 404 JSON (`not_found`) | hauteur au-dessus de l'ellipsoïde GRS80 (m, au millimètre) de la position de référence `ref_x/y/z`, calculée à la lecture par `gc_ecef_to_llh` (port de gnss-codec) ; null si la position manque ou n'est pas à 6 300–6 400 km du centre de la Terre ; ce n'est pas l'altitude au-dessus de la mer (géoïde absent) ; filtres en mètres, bornes incluses, bases sans hauteur écartées ; rien n'est gardé (`src/bases_hauteur.c`) | propre au C ; prouvé par `make essai-bases-vigie` (comparé à un calcul indépendant), `test-bases-hauteur`, `fuzz_bases_hauteur` |
| `POST /api/v1/bases/{mp}/notify-owner` (« Prévenir le propriétaire » ; chantier 14) | pas de route : 404 JSON (`not_found`) | équipe (opérateur, administrateur) : `{"message"}` (1 à 2000 octets, UTF-8 sans caractère de commande sauf saut de ligne et tabulation) envoyé par le courriel du hub (`mh_mail_send`, SMTP_URL/SMTP_FROM) à l'adresse du compte propriétaire, jamais rendue ni journalisée ; réglage `notify_owner` de `bases:vigie` (désactivé par défaut : 403 `feature_disabled`), changement journalisé ; envoi noté dans `base_owner_notices` (base, date, comptes de l'équipe et du propriétaire, état ; pas le texte), rendu par `/bases/{mp}/events` (`notice`) ; un envoi par heure au plus par base et un par heure au plus par propriétaire, toutes bases confondues (429 et `retry_after_s`), un échec ne compte pas ; sans propriétaire, sans adresse ou sans courriel réglé : 409 ; désactiver vide la table ; purge au plafond (≤ 182 jours) (`src/bases_avis.c`, `src/routes_bases_avis.c`, migration 0122) | propre au C (`ROUTES_C_SEUL`) ; prouvé par `make essai-bases-vigie` (faux serveur SMTP), `test-bases-avis`, `fuzz_bases_avis`, `tools/essai_conservation.py` |
| `GET /api/v1/bases/{mp}/receivers` (récepteurs d'une Station ; chantier 12) | pas de route : 404 JSON (`not_found`) | tiré de ce que le hub garde déjà, rien de nouveau collecté : groupe = bases créées par la même demande d'appairage acceptée (`pairing_requests.links`, ordre = `slot`), sinon la base seule (`grouped_by` null, en particulier après la purge de la demande au plafond de conservation) ; pour chaque base : récepteur déclaré (`station_metadata` : `model`, `firmware`, `serial`), dernière télémétrie (`inputs`, `active_input`, `active_kind`, `switches`, `switches_last_hour`, `last_byte_age_s`, `telemetry_at`), dernier ciel (`satellites`, `cn0_mean_dbhz`, `signal_at`) ; données illisibles : null ; un propriétaire ne voit que ses bases (`src/routes_bases_extras.c`) | propre au C ; prouvé par `make essai-bases-vigie` |
| `GET`/`PUT /api/v1/altimetry/settings` ; champs `orthometric_height_m`, `geoid_model`, `orthometric_reason`, `geoid_enabled` de `GET /api/v1/bases-extras` ; champs `agl_source`, `agl_ground_datum`, `agl_ground_geoid_m`, `agl_basis`, `agl_note`, `agl_missing_grid` de `GET /api/v1/rovers/motion` (modèles d'altitude : géoïde des bases, relief des rovers ; carte « Modèles d'altitude » dans Système › Serveur › Conservation) | pas de route : 404 ; la carte affiche « Disponible avec le hub C » ; le hub Rust n'a pas ces champs | réglage dans `settings` (clé `altimetrie`) : altitude des bases éteinte par défaut, géoïde et relief automatiques, réglé par un administrateur, journalisé (`altimetrie_reglage`) ; grilles sous `MH_ALTI_DIR` (chemin absolu, réglé sur la machine), installées à la main par `deploy/altimetrie/installer-grilles.py` ; calcul à la lecture, interpolation bilinéaire, raison quand il n'y a pas de valeur sûre (`src/raster.c`, `geoide.c`, `relief.c`, `altimetrie.c`, `alti_hub.c`, `routes_altimetrie.c`) | propre au C (`ROUTES_C_SEUL`) ; aucune migration ; essais : `tests/test_altimetrie.c`, `fuzz_raster`, `fuzz_altimetrie`, `tools/essai_altimetrie.py`, `deploy/altimetrie/test_installer_grilles.py`, `scripts/test-hub-altimetrie-ui.cjs` ; comparaison à PROJ : `tools/compare_alti_proj.py` ; limites et sources : [altimetrie.md](altimetrie.md) |
| `GET /api/v1/bases-extras` : `country`, `region`, `department`, `regions_available`, filtre `region` (région des bases ; chantier 10) | pas de route : 404 JSON (`not_found`) | pays (`monde.json`, code ADM0_A3), région (`pays/<pays>.json` ; code INSEE pour la France) et, en France, département (`fr/<région>.json`), chacun `{id, name}`, déduits à la lecture de `lat`/`lon` par un test point dans polygone sur les fonds de carte déjà livrés et contrôlés au démarrage (`statics_carte.c` ; Natural Earth, domaine public ; IGN ADMIN EXPRESS, Licence Ouverte 2.0 ; THIRD_PARTY.md) ; contours simplifiés (12 km pays, 3 km régions) : null près d'une côte ou d'une frontière possible ; fonds absents : `regions_available` faux et tout à null ; rien n'est gardé (`src/bases_region.c`) | propre au C ; prouvé par `make essai-bases-vigie` (Nantes, Paris, Bruxelles, pleine mer), `test-bases-region`, `fuzz_bases_region` |
| `GET`/`PUT /api/v1/rover-messages/settings`, `GET /api/v1/rover-messages/history`, `DELETE /api/v1/rover-messages/{id}` (retrait d'un message aux rovers ; réglage dans Système › Serveur › Conservation) | pas de route : 404 ; le réglage affiche « Disponible avec le hub C » ; un message envoyé ne peut pas être retiré | réglage éteint par défaut (table `settings`, clé `rovers:messages:retrait`) ; allumé, chaque `POST /api/v1/rover-messages` est noté (tables `rover_messages`, `rover_message_targets`, migration 0140) ; le retrait envoie un `operator_message` (`data.withdrawn`) aux seuls appareils dont c'est encore le dernier message de l'opérateur ; éteindre efface tout ; purge au plafond de conservation (`src/rover_messages.c`, `src/routes_rover_messages.c`) | propre au C (`ROUTES_C_SEUL`), données de la maquette Vigie, chantier 16 ; la réponse du POST reste celle du Rust et rien n'est noté réglage éteint (le banc compare donc toujours les mêmes tables) ; essais : `tests/test_rover_messages.c`, `fuzz_rover_messages`, `make essai-retrait-messages`, ligne `rover_messages` de `make essai-conservation` ; contrat : `docs/contrat-api-rover/R07-evenements.md` |

### Lecture du corps des requêtes (audit de sécurité de décembre 2026, H-01 à H-03)

Trois défauts propres au C, dans la partie que le Rust reçoit de hyper et de tower-http
(`docs/securite/audit-hub-c-2026-12.md`), corrigés dans `src/http.c`, `src/router.c` et
`src/server.c` :

- **Limite du corps** : elle est lue dans le `Content-Length` quelle que soit son écriture (zéros
  de tête compris, comme `usize::parse`) ; une liste « 5, 5 » est refusée par 400, comme hyper
  (le C l'acceptait) ; le fil réseau n'attend jamais un corps plus gros que la limite.
- **Dépôts volumineux** (`/api/v1/updates/releases/upload`, `/api/v1/receivers/firmwares/upload`,
  `/api/v1/rover/ppk`) : la route est appelée une première fois **avant** la lecture du corps
  (`mh_body_deferred`), à l'endroit où le Rust extrait `Bytes` (après `AuthUser`, ou après le
  quota, `Device` et `Query` pour le PPK). Sans compte : 401 sans rien lire ni garder, et sans
  « 100 Continue ». Avec un compte : le corps est lu, puis la route est rappelée.
- **Corps en morceaux** : décodeur au fil de l'eau (`mh_http_chunked_feed`), ce qui est décodé
  quitte le tampon d'entrée et n'est jamais relu ; CRLF exigé comme hyper ; remorques limitées à
  16 Kio (`TRAILER_LIMIT` de hyper).

Preuves : `tests/test_socle.c` (`morceaux_au_fil_de_l_eau`, `limite_du_corps`, `lecture_http`),
`tools/essai_corps.py` (`make essai-corps` : 13 vérifications sur le hub lancé, mémoire et temps de
calcul mesurés ; 9 échouent avant la correction), scénario `corps_requetes` du banc (16 requêtes,
réponses identiques au Rust), `fuzz/fuzz_http.c` (le corps donné par tranches doit donner le même
verdict et les mêmes octets que d'un bloc).

### Portée d'un compte IA et identifiant de connexion (audit de décembre 2026, H-04 et H-05)

- **H-04** : la portée d'un jeton de compte IA (`agent::check_scope`) était jugée sur la cible
  brute de la requête, alors que le routeur ramène d'abord la forme absolue
  (« http://hôte/chemin ») au chemin. Un compte IA lisait donc le journal de modération, le détail
  et la carte des rovers et le flux temps réel, que le Rust lui refuse (403). Le chemin de la
  requête a maintenant une seule source, `mh_http_request_path` (`src/http.c`), lue par le routeur,
  la garde et la portée (`mh_agent_in_scope`, `src/garde.c`).
- **H-05** : `POST /api/v1/auth/login` passait l'identifiant à PostgreSQL coupé au premier octet
  nul : « admin\0zzz » ouvrait le compte « admin » (avec le bon mot de passe) et le nom forgé
  partait dans le jeton. Le Rust répond 500 (PostgreSQL refuse le texte) ; le C aussi maintenant.

Preuves : `tests/test_socle.c` (`portee_du_compte_ia` : 17 cas × 6 écritures de la cible), scénarios
`agents` (7 requêtes en forme absolue) et `comptes` (2 requêtes) du banc : 7 réponses différaient du
Rust avant la correction, aucune après.

## Étape 1 — comptes (état au 20/11/2026)

| Module Rust | C | État |
|---|---|---|
| `auth.rs` (fonctions pures) | `src/auth.c` (phase 1, #274) | équivalent prouvé (oracle, 8 555 cas) |
| `auth.rs` (`AuthUser`, `session_current`, `tls_admin_guard`) | `src/comptes.c`, `src/agent_auth.c` | **fait** : cookie, `Authorization: Bearer`, `?token=`, génération de session, mode sans connexion ; jetons `ai1.` des comptes IA (portée, argon2, quota de 120 par minute) depuis l'étape 3 |
| `sessions.rs` | `src/comptes.c` | **fait** |
| `securite.rs` (verrouillage, alertes, messages) | `src/quotas.c`, `src/comptes.c`, `src/routes_comptes.c`, `src/securite_demarrage.c` | **fait**, courriel aux administrateurs compris (`evenement` aussi) ; `reset_password_local` fait (mh-hubctl, voir « Outil d'exploitation hubctl ») ; `verifier_demarrage` (alertes critiques `securite:demarrage:sans-connexion` et `securite:demarrage:publication:<adresse>`, lecture de `HUB_PUBLISHED_ADMIN`) **équivalent prouvé** depuis la mission 17 : scénarios `alertes_demarrage` et `comptes_sans_connexion`, essai `alertes_demarrage` de `test_socle`, cible `fuzz_securite_demarrage` |
| `rover_devices::Limiter` | `src/quotas.c` | **fait** (sert aussi aux routes des rovers plus tard) |
| `alerts.rs` (`raise`, `escalate`, `notify_event`) | `src/comptes.c` | **fait** pour les alertes de sécurité ; `send_mail`, webhook, Telegram : étape 3 |
| `mfa.rs` | `src/mfa.c`, `src/qr.c` | **fait**, `qr_svg` compris (QR code identique à la crate qrcode 0.14.1) |
| `api/mfa.rs`, `api/password.rs`, comptes de `api/core.rs` | `src/routes_comptes.c`, `src/routes_users.c` | **toutes les routes de l'étape 1 équivalentes prouvées** (23) |

Scénarios : `comptes` (45 requêtes), `comptes_gestion` (86), `comptes_mfa_requise` (13),
`comptes_sans_connexion` (12), `mfa_motdepasse` (30), `mfa_setup` (15), `mfa_setup_url` (15),
`courriel` (18), `courriel_url` (18), `verrouillage` (7) : **0 écart, bases identiques**, 18
courriels identiques.

## Étape 2 — bases, flux, caster (état au 20/11/2026, PR #278)

Fait : état et rechargement du caster, fichiers du caster (castercfg.rs) octet pour octet, lecture
des bases et des bancs, vue d'ensemble, faux caster du banc (C, libevent). Scénarios `caster` (15),
`caster_illisible` (15), `caster_absent` (15), `bases_lecture` (52) : 0 écart, fichiers et bases
identiques.

**Bilan au 21/11/2026 après le lot C (hôte, aide, rovers, VBS, inspection, IA, moteur) : 270 routes équivalentes prouvées sur 270** (249 avant le moteur, 242 avant VBS et IA, 235 après le lot C aide, 233 après le lot C hôte, 207 après l'étape 3d, 203 après #291, 162 après
#290, 130 après #287, 77 après #286, 42 après #283, 32 avant). L'étape 2 est finie (`GET /rtcm/inspect/{mp}` et
`classify::decode_full_json` porté dans `c_port/` au lot C). Tâches de fond : boucle VBS faite au
lot C ; journal des avertissements du hub en base : voir le lot C (VBS, inspection) ci-dessous.

### Étape 3b (PR #290, dépend de #287) : API des stations, enrôlement, appairage, appareils de rover

- **API des stations** (`src/station.c`, `routes_station.c`, `routes_station_w.c`,
  `routes_station_advice.c`) : extracteur `Station` (jeton `st1`, refus dans l'URL, portées, quota
  par jeton `HUB_STATION_QUOTA_PER_MIN`, HTTPS sauf boucle locale), `meta` (clé de publication
  `updates::signing_key` au format PKCS#8 v2 de ring, lue, créée, reprise d'une rotation préparée),
  `status` et santé d'un flux (instantané QC, dates RFC 3339 lues comme chrono), générations et vue
  Ginan, contrôle de position (écart référence − 1005 par `gc_enu_delta` du port C), historique,
  constats sur le flux (document 10 complet : antenne, messages, éphémérides, GLONASS, cadence,
  datation, demi-cycles, variantes de signal, qualité par signal, télémétrie), événements (curseurs,
  attente), métadonnées, consultation d'opérations (UUID comme `uuid::Uuid::parse_str`), écritures
  idempotentes (télémétrie, changement de référence, métadonnées : Idempotency-Key, If-Match, rejeu
  avant les préconditions, empreinte du corps par PostgreSQL), AC des stations (`station-ca` : PEM lu
  comme la crate pem 4.0.0, ServerBundle comme serde).
- **Enrôlement et appairage** (`routes_enrol.c`, `routes_pairing.c`) : `pairing::tls_only` (HTTPS
  seulement, `cache-control: no-store`), preuve Ed25519 (`pairing_proof.rs` : OpenSSL contre ring),
  code du § 20.2, invitations (claim, confirm), demandes d'appairage (ouverture, révélation,
  interrogation, confirmation, annulation), acceptation par l'opérateur (code saisi, création de
  bases et de jetons), refus, validation automatique (réglage, zone, exclusions, plafonds, nom pris)
  et son annulation ; limite de 16 Kio des routes d'appairage dans la table des routes.
- **Appareils de rover** (`routes_rover_devices.c`) : extracteurs `Manager` (compte ou application
  `ra1`), `Device` (`rv1`), `Eraser` ; création, liste, révocation, effacement R10, session vue du hub.
- **mh-poller** : expiration chaque seconde des invitations et des demandes d'appairage
  (`pairing::spawn_expiry`), alertes `pairing:*` résolues.
- **Serveur** : HTTPS des stations servi avec le lot du Rust (`server-bundle.json`) ; fermeture
  différée après une réponse directe (413) quand le corps n'est pas lu (réponse perdue en TLS sinon).
- **Lecteur des corps** : `Option<Vec<Value>>`, `Vec<String>` obligatoire, structure en
  `deny_unknown_fields`. `sql_rust_extract.py` : k-ième fonction d'un nom (`from_request_parts#2`),
  constantes sur plusieurs lignes ; 270 requêtes reprises mot pour mot (`make sql-rust-check`).
- **Banc** : HTTPS des stations (`"tls": true` : AC et certificat d'essai tirés par openssl, posés
  chez les deux hubs ; le Rust les reprend sans rien réémettre), Station d'essai qui signe ses
  requêtes (`"signer"`), aléas et clés communs aux deux hubs (`${ALEA_B64:…}`, `${ALEA_SHA:…}`,
  `${CLE_PUB:…}`), clé de publication commune (`cle_ed25519`), instants communs (`${MAINTENANT…}`).
  Scénarios ajoutés : `stations_lecture` (96 requêtes), `stations_ecriture` (92), `stations_conseils`
  (18), `stations_meta` (26), `stations_quota` (9), `stations_enrolement` (39), `appairage` (81),
  `rover_appareils` (50) : 0 écart, bases identiques.
- **Banc complet** (71 scénarios, 2 327 requêtes, oracle des QR codes compris) : 2 327 réponses
  identiques, 0 écart, bases identiques. `make check`, `make normes` (gcc 14 et clang 18, 0
  avertissement), `make compare` (oracle : JSON, courriel, QR, castercfg, rovers) propres.
- **Fuzzing** : `fuzz_station` (UUID, dates RFC 3339, base64, PEM, clé et code d'appairage, écriture
  des dates) ; a trouvé un débordement d'entier sur une date extrême (corrigé).
- Défauts du Rust relevés : panique de `signal_variants` sur un signal dont l'octet 2 coupe un
  caractère (voir les écarts).

### Étape 3 (PR #287, dépend de #286) : suivi des rovers, puis 53 routes

- **mh-poller : suivi des rovers clients** (`rover_watch::observe`, `per_ip` déjà fait) :
  `src/rovers.c` reprend `rovers.rs` (piste GGA sur 10 minutes, temps par qualité, TTFF, pertes de
  fix, sauts, demi-tours, quantiles de vitesse, classement statique / piéton / agricole / véhicule /
  drone / position figée, logiciel d'après le User-Agent, signalements par session) ; le poller écrit
  `rover_sessions` (toutes les 15 s ou au changement de classe), `gga_points` (une par minute) et
  `rover_flags` (événements `rover_flag` par NOTIFY). Réels identiques au bit : **oracle** (commandes
  `rv*` de `oracle/src/main.rs`, `tools/compare_rovers.py` dans `make compare` : 94 664 cas, 0 écart).
  Banc : `suivi_rovers` (neuf instantanés de /net), et les tables des rovers désormais comparées dans
  `collecte` et `temps_reel` (seules les durées horloge `class_seconds`, `time_vbs_s`, `age_s` masquées).
  **Banc, `suivi_rovers` (13/12/2026)** : écart intermittent sur `gga_points` (5 points seulement
  côté Rust), relevé par `make banc`. Ni le C ni le Rust en défaut : les deux appliquent la même règle
  (un point au premier tour qui voit un GGA nouveau, si une minute au moins s'est écoulée à l'horloge
  du tour depuis le point précédent : `rover_watch.rs`, `poller.c` `rv_observe`). Les rovers 51, 52,
  53, 56 et 57 ont leur premier point au premier tour (démarrage du hub) ; posé à 52 s du début du
  scénario, le dernier instantané était vu au 12ᵉ tour, 60,0 s pile après ce point, et chaque hub
  l'écrivait ou non selon quelques millisecondes de retard. Reproduit à coup sûr sous charge (six
  boucles de calcul sur quatre cœurs : 3 passages sur 3 en écart), jamais au calme. Le dernier
  instantané est maintenant posé à 70 s (vu au 15ᵉ tour au moins, point écrit des deux côtés) et
  l'attente finale passe de 75 à 93 s ; explication dans le scénario (`_calendrier`). Après : 0 écart
  sur `gga_points` en 3 passages, dont 2 sous la même charge. Rien n'est masqué.
- **Routes** : fichiers statiques et page Vie privée (fichiers lus au démarrage, `MH_STATIC_DIR`,
  `MH_CHARTE_CSS` ; gabarit repris par `tools/pages_rust.py`, `make pages-check`), sous-titre (PUT),
  applications de flotte, rovers de contrôle, VBS côté hub (9), comptes IA (jeton `ai1`, agents,
  propositions et décisions, budget de l'IA), Decipede côté équipe, jetons et invitations des
  stations, message de l'opérateur, API publique des rovers (bases, conseil, quota par adresse).
- **Outils** : `mh_body_axum` (rejets d'`axum::Json` seul : 415/400/422 en text/plain), `Query` i32 et
  entiers lus comme `core::num`, `mh_station_reply`, `mh_squery`, `mh_utc3` (`station::utc`),
  `sql_rust_extract.py` lit aussi les méthodes d'un bloc `impl` et `pub(super)`.
- **Banc** : corps binaires comparés en hexadécimal, `cles_json_masquees` (clé d'un jsonb). Scénarios
  ajoutés : `suivi_rovers`, `pages_statiques`, `vie_privee_*` (3), `branding`, `rover_apps`,
  `rovers_controle*` (5), `vbs_hub*` (2), `agents`, `decipede_equipe*` (3), `jetons_stations`,
  `invitations_equipe`, `rovers_public`. Banc complet (63 scénarios, 1 916 requêtes, oracle des QR
  codes compris) : 1 916 réponses identiques ; une seule différence de base, `caster:down` levé par un
  seul des deux pollers sur `rovers_public` (course de fin de scénario, voir les écarts) : attente
  ajoutée, rejoué deux fois, 0 écart.
- Corrections : `mh-poller` ne passe plus un tableau nul à `qsort` quand /net est vide (UBSan).

### Étape 3d (PR à venir, dépend de #291) : tâches de fond de mh-poller, agent réseau

- **Surveillance automatique** (`watch.rs`, `src/watch.c` + `src/watch_db.c`) : `diagnose` (station
  muette, antenne déplacée par PPP, RTK ou ajustement du réseau, position 1005, réseau internet,
  équipement, pas assez d'observations ; résumés écrits comme `format!` de Rust : `{:.3}`, `{:+.3}`),
  la grande requête de `run_once` (tableau constant de `sql_rust.h`, plus de 4 000 octets), `apply`
  (base_watch, alertes `watch:*` par verdict, `watch:declared` pour un changement de référence
  déclaré, `demote` en mode commun, rétrogradation, quarantaine, correction de la position
  déclarée `corrected_position`, retour à l'actif, `set_state` en transaction avec `hub.actor`),
  puis fichiers du caster et coupure des sources mises en quarantaine.
- **Agent réseau** (`fleet.rs`, `src/fleet.c` + `src/fleet_db.c`) : `correlate` (familles des
  verdicts et des agents des stations, `signal.sats` mesuré par le hub, mode commun à 30 %),
  `describe`, `tick` (alertes `fleet:*` levées et résolues, modes communs rendus à la
  surveillance), `compute` avec le cache de 30 s, `station_context`. Routes : `GET /fleet/agents`,
  `GET /agent/brief` (vue d'ensemble : bases, alertes, sessions, SSR, rapports, agents internes),
  `GET /station/fleet-context` (API des stations, sans le nom des autres bases).
- **VBS** : `DELETE /vbs/coordinates/{mp}` (fichiers du caster réécrits ; scénario `vbs_coordonnees`).
- **Notifications** (`alerts::dispatch`, `notify_owners`, `src/notify.c`) : webhook global et
  Telegram, canaux du propriétaire (webhook, Telegram, courriel), mémoire des envois (un canal
  servi n'est pas rejoué, propriétaire en échec mis de côté 10 s, 20 s… 10 min), marquage
  `notified_at` sans canal ; client HTTP POST JSON par libevent (`evhttp`), TLS par
  `bufferevent_openssl` (certificat et nom vérifiés, délai 10 s).
- **Purge et vie privée** (`db::purge`, `db::privacy_check`) toutes les heures (traces GGA selon
  `ROVER_TRACK_HOURS`, clés d'idempotence, 12 tables de séries, sessions, alertes, signalements ;
  `RETENTION_DAYS` invalide refusé ; alerte `privacy:rovers`) ; **ordres firmware sans suite**
  (`receivers::check_stalled`) à la minute.
- **Boucle de 10 s du Rust** (`rover_events::spawn`, `src/rover_fond.c`) : travaux RINEX
  interrompus au démarrage, surveillance des bases servies aux appareils (`watch_once` :
  quarantaine, dégradée, rétablie, changement de base, référence, couverture), constats du flux
  (`station::advice_watch`, règles de `routes_station_advice.c` déplacées dans `src/advice.c`),
  avis d'échéance des jetons, fichiers des travaux RINEX et PPK, événements de plus de 7 jours.
  `rover::public_bases` sans requête HTTP (`src/rover_bases.c`) pour le poller.
- **SQL** : `sql_rust_extract.py` reprend aussi les requêtes construites par `format!` sur une
  valeur choisie dans une liste fermée (5ᵉ élément : variables substituées, une requête par
  valeur : tables de la purge, `{col}` de `dispatch`, `{table}` de `corrected_position`) ;
  396 requêtes vérifiées par `make sql-rust-check`.
- **Oracle** : commandes `diag` et `fleet` (le vrai `watch::diagnose` et `fleet::correlate`),
  `tools/compare_watch.py` dans `make compare` : 6 000 cas, 0 écart.
- **Banc** : faux destinataire des notifications (`"webhook"` : `ALERT_WEBHOOK_URL` et
  `${WEBHOOK_PROPRIO}` propres à chaque hub, envois comparés comme ensembles), `sql_avant`
  (données posées avant le démarrage des hubs : la purge tourne dès le démarrage), contrôles
  `DO $$ … RAISE` dans les scénarios ; `base_watch` comparée dans tous les scénarios (retirée des
  tables ignorées de 50 scénarios), alertes toutes comparées (`securite:demarrage:*` comprises depuis la mission 17 : avant, le hub C ne les levait pas et le banc les écartait),
  `base_watch.evidence.silent_s` masqué (horloge). Scénarios ajoutés : `surveillance` (dix bases,
  trois passages, 23 notifications), `fond_purge`, `fond_purge_invalide`, `fond_rovers`.
- **Fuzzing** : `fuzz_fleet` (agents des stations et indices relus comme serde_json,
  rapprochement, contexte, diagnostic) : 3,1 millions d'exécutions, aucun défaut.

### Étape 3c (PR #291, dépend de #290) : mises à jour, firmwares, rovers, rapports, recherche, Decipede

- **Mises à jour** (`src/updates.c`, `routes_updates.c`, `routes_updates_st.c`) : 15 routes de
  `api/updates.rs` — dépôt d'une version (en-têtes lus comme `HeaderValue::to_str` puis `trim`,
  ELF, verrou `ROTATION`), signature Ed25519 du JSON canonique par OpenSSL avec la clé PKCS#8 v2 de
  ring (graine lue depuis `signing.key`), liste, manifeste signé (`to_vec_pretty` : écriture indentée
  ajoutée à `src/json.c`), binaire, retrait, plans par lots (`NewRollout` à `#[serde(flatten)]` :
  `mh_serde_struct_flat` garde les clés inconnues comme `Content` puis lit `Plan` avec les messages
  de serde, sans chemin, à la position de la fin de l'objet ; `updates::assign` et l'aléa FNV par
  station), liste, détail, annulation, reprise, effectif, changement de clé (préparée, déclaration et
  re-signatures en une transaction, puis mise en service), côté station (entrée, binaire avec
  `Range: bytes=N-`, rapport et rejeu).
- **Firmwares des récepteurs** (`routes_receivers.c`) : 10 routes de `api/receivers.rs` — dépôt
  (`check_upload` : Septentrio `.suf` et produit, Unicore `.pkg`, en-tête du paquet, build),
  liste, retrait (fiche gardée si commandée), ordres (bornes de dates, unicité → 409), liste
  (`expired`, `stalled` à l'heure du hub), annulation, fiche du récepteur d'une base, côté station
  (ordre, fichier, rapport, alertes `receiver:update:*`). Fonction fermée (`HUB_RECEIVER_FIRMWARE`)
  rejouée par un scénario à part.
- **Rovers** (`routes_rover_events.c`, `routes_rover_public.c`) : événements d'un appareil (curseur,
  purge, attente), message de l'opérateur (bases servies, zone, tous ; `emit` en transaction),
  lecture des travaux RINEX (état, fichiers, téléchargement ; la production attend le moteur),
  conseil sur un point ou un polygone GeoJSON (`parse_polygon`, `area_km2`, `sample_zone`,
  `advise_zone`).
- **Rapports d'erreur** (`src/reports.c`, `routes_reports.c`) : réception (station, appareil,
  anonyme avec empreinte de l'adresse, quotas par heure, 32 Kio), groupes, export, suivi ;
  expurgation (`scrub` : secrets des adresses, jetons, mots de passe, phrases NMEA, IPv4 publiques ;
  `scrub_context`), empreinte de regroupement, messages de `uuid::Uuid::parse_str`.
- **Recherche** (`routes_search.c`), **création des invitations** (`Vec<Entry>` en
  `deny_unknown_fields` : `MH_T_STRUCTVEC`), **Decipede côté firmware** (`routes_decipede_fw.c` :
  config.json, télémétrie, manifeste et fichiers de firmware).
- **Dates de chrono** (`src/chrono.c`) : `DateTime<Utc>` lu par serde comme chrono 0.4.45
  (`parse_rfc3339_relaxed` : blancs Unicode, `t`/`T`/espace, `UTC`, `−`, minutes de décalage,
  secondes intercalaires, bornes de `NaiveDate`, messages de `ParseError`), écrit par serde
  (`AutoSi`) et par `to_rfc3339_opts(Secs)`, `format("%d/%m %H:%M")`.
- **Lecteur des corps** : `MH_T_UTC`, `MH_T_OPT_UTC`, `MH_T_OPT_UUID`, `MH_T_STRUCTVEC`,
  `mh_serde_struct_flat` (flatten), `mh_serde_struct_plain` (`serde_json::from_slice` seul, sans
  chemin dans le message).
- **Oracle** (commandes `chrono`, `verok`, `assign`, `sign`, `scrub`, `scrubctx`, `fp`, `uuid` de
  `oracle/src/main.rs`, le vrai code du hub, de chrono et de uuid) : `tools/compare_updates.py`
  (dates, versions, plans, signatures au bit près) et `tools/compare_reports.py` (expurgation,
  empreinte, uuid) dans `make compare` : 0 écart.
- **Banc** : `corps_hex` (corps binaire), `verifier_signature` (signature Ed25519 de la forme
  canonique vérifiée par openssl dans la réponse de chaque hub : l'heure de publication, à la
  seconde, peut différer d'un hub à l'autre), `pause_s`, `capturer_regex`,
  `MAINTENANT_FIGE_PLUS_1J`. Scénarios ajoutés : `mises_a_jour` (132 requêtes), `firmwares` (94),
  `firmwares_fermes` (16), `rovers_evenements` (77), `rapports` (52), `recherche` (33),
  `invitations_creation` (36), `decipede_firmware` (28) : 0 écart, bases et fichiers identiques.
- **Banc complet** (79 scénarios, 2 795 requêtes, oracle des QR codes compris) : 2 795 réponses
  identiques ; une seule différence de base, due au scénario (`invitations_creation` : une date
  tirée à chaque requête, donc différente d'un hub à l'autre ; remplacée par une date figée,
  rejoué : 0 écart).
- **Fuzzing** : `fuzz_updates` (dates, corps à flatten, plan, versions, expurgation, contexte,
  uuid, corps de rapport) : plusieurs millions d'exécutions, aucun défaut.
- Relevé sur le Rust : un `null` relu depuis `Content` (flatten) s'écrit « null » dans le message
  (pas « unit value ») ; deux changements de clé dans la même seconde échouent (lien
  `signing.key.prev-<seconde>` déjà présent : 500, déclaration enregistrée, clé non mise en service)
  — même comportement en C.

### Lot C, hôte (branche `travail/hub-hote`) : casters publics, accès DNS, hôte

- **Casters publics** (`src/routes_public_casters.c`) : 8 routes de `api/public_casters.rs` et
  `public_caster_snapshot.rs` (liste, création validée, actions, aptitude à la publication avec
  tous les codes de problème, accès DNS associé, casters d'une base, membres par pages de 100,
  liste complète des membres). État désiré seulement, audité ; rien n'est appliqué (`applied` :
  false), comme le Rust. Lecteur des corps : `MH_T_I32`, `MH_T_U64`, `MH_T_UUID`, `MH_T_U32VEC`,
  `MH_T_ENUM` (variantes unitaires en texte ou en objet `{"x": null}`, messages de serde_json :
  « unknown variant », « key must be a string », chemin `action.enable`), `mh_body_deny` ;
  `mh_query_deny` (Query en `deny_unknown_fields`). Scénario `casters_publics` : 143 requêtes,
  0 écart, base identique. `fuzz_serde` et `fuzz_query` étendus aux nouveaux types.
- **Accès DNS** (`src/dns.c`, `src/routes_dns.c`) : 4 routes de `api/dns_credentials.rs`,
  coffre de `dns_vault.rs` (HKDF-SHA256 puis ChaCha20-Poly1305 par OpenSSL, base64 standard
  avec bourrage, clé et clair effacés par `OPENSSL_cleanse`), vérification de `dns_probe.rs`
  (client HTTPS libevent : adresses fixes, aucune redirection suivie, 7 s par requête, 15 s en
  tout, 64 Kio au plus, signature OVH SHA-1). Banc : `dns_sceller` (secret scellé par le C, que
  le Rust ouvre : résultats `invalid_zone`, `invalid_credentials` sans aucun appel réseau) et
  `dns_ouvrir` (le C ouvre les secrets scellés par chaque hub) ; scénario `acces_dns` : 59
  requêtes, 0 écart, base identique. `tests/test_dns.c` (dans `make check`) reprend les essais
  Rust du coffre et de la vérification contre un faux fournisseur local (Cloudflare : requête et
  jeton, 302, 401, 64 Kio + 1, JSON illisible ; OVH : heure puis requête signée) ; `fuzz_dns`.
- **Hôte** (`src/host.c`, `src/routes_host.c`, `src/routes_resources.c`, `src/local_ctl.c`) :
  `host` (7 routes : état et suggestions, historique, relevés de l'agent et alertes du serveur,
  événements du pare-feu, demandes d'action, rapport de redondance), `resources` (4), `storage`,
  `failover` (2). Contrôleurs locaux (`local_control.rs`) : socket Unix d'un dossier 0700 et d'une
  socket 0600 du même utilisateur, ouverts sans lien symbolique (`openat`, `/proc/self/fd`), pair
  vérifié (`SO_PEERCRED`, seule extension GNU, isolée dans `local_ctl.c`), une ligne de 4 Kio au
  plus, 30 s, par libevent. Rien n'est exécuté sans contrôleur configuré (`HOST_MAINTENANCE_SOCKET`,
  `FAILOVER_CONTROL_SOCKET`, absents par défaut). Banc : faux contrôleurs locaux (`"controle"`,
  `controle_reponses` : réponses JSON, brutes ou silence ; demandes reçues comparées requête par
  requête), `env` avec `{racine}`, `fichiers_hub` avec texte, instants (`${MAINTENANT_MS…}`) et
  droits, `BANC_CORPS=1` (corps du Rust en mode bavard). Scénarios `hote` (80 requêtes),
  `hote_controles` (71), `hote_sans_agent` (14) : 0 écart, bases identiques. `fuzz_hote` (rapport
  de redondance, relevé, suggestions, dates RFC 3339).
- **Bilan du lot C** : 26 routes de plus équivalentes prouvées ; scénarios `casters_publics`,
  `acces_dns`, `hote`, `hote_controles`, `hote_sans_agent` : 367 requêtes, 0 écart.

### Lot C, rovers (branche `travail/hub-rovers`) : passerelle WebSocket, RINEX, PPK, portail RINEX

- **Port C du moteur GNSS repris dans cette branche** : `c_port/` (gnss-codec et gnss-engine, lots 1
  à 3, prouvés au bit près sur la branche `travail/vrs`) recopié, **rattrapé sur le moteur Rust de
  cette branche**, plus ancien que celui de `travail/vrs` (#272 n'y est pas) : `ge_ppp.c` (seuil
  géométrie libre sans le plancher de 30 s, Melbourne–Wübbena et rejets de phase sans durée
  minimale), `ge_ar.c` (sans `min_arc_step_s`), `ge_products.c` (SBAS lu comme les autres dans les
  RINEX de navigation), `ge_obs.c` (distance grossière des MSM7 arrondie vers le bas) ;
  `ge_bases.c` et `ge_netrtk.c` (propres au moteur de #272) non repris. Compilé dans le Makefile du
  hub avec les options de c_port (C23, `-ffp-contract=off`) en archives `build/libgnss*.a`
  (`make normes` : 48 fichiers de plus, gcc 14 et clang 18, 0 avertissement). À la fusion avec
  `travail/vrs`, prendre la version de `travail/vrs` (moteur de #272) en même temps que ses crates.
- **Passerelle WebSocket des rovers** (`api/rover_ws.rs`, `src/routes_rover_ws.c`, `src/rover_ws.c`,
  `src/rover_gw.c`, `src/rover_gga.c`) : ticket (public ou d'appareil, usage unique, 30 s, 10 000 au
  plus), extracteurs dans l'ordre du Rust (Path, Query, WebSocketUpgrade d'axum, refus partagés avec
  `core::ws`), contrôles sans effet avant le ticket (montage, 200 places), sous-protocole
  `ntrip.v2.rtkc`, puis session dans le fil réseau (libevent) : GGA exigée 10 s pour NEAR et
  VBS, client NTRIP v1 vers le caster (10 s pour se connecter, 15 s pour la ligne d'état, en-têtes
  HTTP lus, réponses ICY), trames RTCM 3 entières relayées une par message (Framer de gnss-codec),
  GGA relayées (une par seconde, `accept_gga` : `parse_gga` de gnss-codec), message de 4 096 octets
  au plus, contrôle toutes les 5 s (appareil révoqué : 4401 ; événements R7 poussés), fermetures
  avec la raison JSON du Rust. Nom NTRIP à usage unique `ws-…` d'une session d'appareil : vu par
  `GET /rover/session` et l'effacement R10 (`gateway_hashes`), oublié à la révocation
  (`forget_device`, aussi par la révocation d'une application) ; **mh-poller** le reconnaît
  (`gateway_device_of` de `rover_events::watch_once`) par une table que le back-office recopie
  (fichier privé 0600, `$MH_RUN_DIR/passerelle-ws`, sinon `<HUB_ARCHIVE_DIR>/_jobs/.prive/passerelle-ws` ; voir P-08 plus bas).
  Banc : **faux caster NTRIP** (`tools/faux_caster.c`, 4ᵉ argument : port NTRIP ; réponses
  `ntrip_<montage>.tete`/`.tetehex`/`.donnees`/`.fin`), échanges NTRIP comparés (requête, GGA
  relayées, fermetures ; nom `ws-…` vérifié puis masqué). Scénario `rovers_passerelle` : 88
  requêtes (dont 23 WebSocket et 27 échanges NTRIP), 0 écart, base identique.
- **RINEX des bases** (`api/rover_rinex.rs` : create, run_job, produce ; `archive.rs` : hours,
  read_hour, build ; `src/archive.c`, `src/routes_rover_rinex.c`, `src/rinex_outils.c`) : travail
  détaché (fil de `fond.c`), archive horaire brute ou compressée (gzip relu par zlib avec les
  messages d'erreur de flate2), flux (Feeder), décimation, RINEX 3.04 d'observations et de
  navigation (écrivains de gnss-engine), reçu (couverture, trous, éphémérides, coordonnée diffusée,
  empreintes). Scénarios `rovers_rinex` (58 requêtes : 26 refus, 5 travaux exécutés sur une archive
  simulée, état, fichiers, RINEX comparés) et `rovers_rinex_ferme` (archive désactivée) : 0 écart.
- **PPK** (`api/rover_ppk.rs`, `ppk.rs` : decode_bounded, decode, run, csv ; `src/ppk.c`,
  `src/routes_rover_ppk.c`) : dépôt du journal (32 Mio au plus), travail détaché, un calcul à la fois
  (verrou : sémaphore du Rust), échéance de 10 min, ligne de base de gnss-engine (`ge_baseline`),
  bilan (`Summary` écrit comme serde), positions.csv (`{:.N}` de Rust). Scénario `rovers_ppk` : 45
  requêtes (6 calculs : rover en cercle à 12 km et rover immobile avec ambiguïtés fixées, journal à
  moitié hors de l'archive, hors de l'archive, sans MSM, base sans coordonnée), 0 écart.
- **Portail RINEX** (`api/rinex_portal.rs`, `src/routes_rinex_portal.c`) : noms longs IGS, cache de
  10 min (3 produits), conformité (`rinexqc`), Hatanaka (`crinex`), **gzip identique à celui du
  Rust** : `src/gz.c`, port C du compresseur de miniz_oxide 0.9 (moteur de flate2 1.1 dans le hub ;
  zlib ne donne pas les mêmes octets). Scénario `rinex_portail` : 35 requêtes, 0 écart (fichiers
  comparés décompressés : leur date de création change d'un hub à l'autre).
- **Oracle Rust séparé** `c/rtkc-hub/oracle-gnss` (le vrai `archive::hours`, `read_hour`,
  `build`, `ppk::decode_bounded`, `decode`, `run`, `csv`, `crinex::compress`, `rinexqc::check_obs`,
  et `accept_gga`, `gz` recopiés de leurs modules privés) et `tools/compare_gnss.py` contre
  `build/mh-gnss oracle` : données simulées par `mh-gnss archive` / `mh-gnss rover` (ciel commun,
  heures compressées, fichiers abîmés ; `make compare-gnss`) : **20 278 cas, 0 écart** (RINEX 62,
  lecture des heures 25, GGA 20 003, PPK 16 dont 11 calculs menés au bout, gzip 6 textes et 62 RINEX,
  Hatanaka 52, conformité 52) ; seule tolérance : la date de création des RINEX (horloge du
  système, ligne PGM / RUN BY / DATE), masquée.
- **Banc** : étapes `archive_rtcm` (archive simulée commune aux deux hubs, instants communs),
  `journal_rover` (journal RTCM 3 simulé, en hexadécimal pour `corps_hex`), `attendre_sql`
  (travaux détachés finis dans les deux bases), options `gunzip` (fichier comparé décompressé),
  `masques_entetes` ; `corps_hex` substitué ; `${…}` des instants ; en-têtes
  `sec-websocket-protocol`, `sec-websocket-accept` comparés. Correction du client WebSocket du
  banc : les trames arrivées dans le même paquet que la réponse 101 étaient perdues (le hub Rust
  envoie ses premières trames tout de suite : échanges vides au hasard).
- `make fuzz` (60 s par cible) : toutes les cibles propres, sauf `fuzz_mail` (préexistant, code non
  touché par ce lot : ligne d'en-tête de plus de 998 caractères dans `mh_mail_build`, entrée gardée
  hors du dépôt) ; à reprendre à part.
- **Fuzzing** : `fuzz_rover_ws` (trames du rover, GGA, ligne d'état et en-têtes du caster, flux
  RTCM 3 par morceaux), `fuzz_rinex` (journal PPK, heure d'archive brute et gzip, compression gzip
  relue par zlib, corps RinexBody).

#### Écarts connus du lot C (rovers)

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| Ligne de la réponse du caster (passerelle) | sans limite (`read_line`) | 64 Kio au plus (`caster_unavailable`) | borne mémoire |
| Rover parti avant la boucle principale (connexion au caster, ligne d'état) | vu seulement à la lecture suivante du WebSocket | session arrêtée tout de suite | rien ne peut plus être relayé ; aucune différence visible côté rover |
| Nom du caster résolu en plusieurs adresses | essais successifs | première adresse (getaddrinfo) | `bufferevent_socket_connect_hostname` sans base DNS ; banc et production en 127.0.0.1 |
| Table des noms des sessions d'appareil pour mh-poller | mémoire du processus | fichier privé (`MH_RUN_DIR`) | le poller est un programme à part |
| Arrêt du hub pendant un calcul RINEX ou PPK | travail abandonné (resté `running`) | travail terminé avant l'arrêt (`mh_fond_attendre`) | arrêt propre du C ; voir aussi les défauts |
| Taille d'une trame WebSocket du rover | 16 Mio (tungstenite) | 1 Mio | borne mémoire (comme `core::ws`) ; le message reste limité à 4 096 octets des deux côtés |

#### Défauts du Rust relevés (décrits, non corrigés)

- **`caster_silent` ne peut jamais arriver** (`rover_ws::session`) : l'attente de 30 s des données du
  caster est recréée à chaque tour de `select!`, et le tic de 5 s en fait un toutes les 5 s ; un
  caster muet garde la session ouverte indéfiniment. Le C reproduit ce comportement.
- **PPK interrompu par un redémarrage** : `rover_events::spawn` marque en échec les travaux RINEX
  `queued`/`running`, pas les travaux PPK, qui restent `running` pour toujours (`positions.csv` :
  409 sans fin pour le rover).
- **Portail RINEX** : `kind` n'est vérifié qu'après le calcul (une valeur fausse coûte une
  conversion complète et remplit le cache) ; la clé du cache arrondit les dates à la seconde (deux
  demandes qui ne diffèrent que par les millisecondes reçoivent le même reçu).
- **Passerelle** : avant la boucle principale (connexion au caster, jusqu'à 25 s), les pings du rover
  ne reçoivent pas de pong.
- **Courriel (lettre 0.11)** : le pliage des en-têtes ne coupe qu'aux espaces ; un sujet ASCII d'un
  seul mot de plus de 998 octets donne une ligne d'en-tête trop longue (RFC 5322, 2.1.1). Trouvé par
  `fuzz_mail` ; reproduit en C (la propriété du fuzz admet ce seul cas ; depuis email-encoding 0.4.3,
  lot 7, aussi une suite de mots faits de tabulations seules, devant lesquels on ne va plus à la ligne).

### Lot C : « Demander à l’assistant IA » (`POST /api/v1/ai/ask`)

- `ai::ask`, `check_budget`, `truncate_context`, `cost_eur`, `estimate_tokens` et `agent::ai_ask` :
  `src/routes_agent.c` (contexte : résumé `brief_value`, fiche et dernière suite RTCM de la base
  visée ; réservation `pending` au coût au pire, puis `done`/`failed`, ou `refused`), `src/ai.c`
  (lecture de la réponse : texte avec pertes, `ApiResponse` comme serde_json, blocs « text »
  joints, erreurs d'anyhow au caractère près), client HTTP(S) de `src/notify.c` étendu (en-têtes,
  corps de la réponse, 180 s). Raisons des statuts HTTP : table complète du crate `http`.
- Banc : **faux serveur de l'API Messages** (`FauxFournisseurIA` : requêtes comparées une à une, en-têtes,
  modèle, consigne et contexte, dates masquées) ; scénarios `ia_demander` (37 requêtes : refus,
  10 réponses du faux serveur, dont HTTP 429/418/503, HTML, bloc sans type, jetons négatifs ou au
  maximum de u32, UTF-8 invalide ; plafonds par requête et du mois) et `ia_injoignable` (port fermé
  commun : « error sending request for url (…) »), 0 écart, bases identiques, deux passages.
- `fuzz_ai` (réponse de l'API) : a trouvé dans `src/serde.c` (code antérieur) la chaîne citée par
  « invalid type: string … » coupée à 500 octets, au milieu d'un caractère ; corrigé : chaîne
  entière, échappée comme `<str as Debug>` (table `src/str_debug_table.h` produite par
  `tools/debug_str`), 4 000 documents identiques à serde_json.
- Défauts du Rust : `input_tokens as i32` écrit -1 en base pour 4 294 967 295 jetons, et le coût
  (12 884 €) compté dans le mois bloque toute demande suivante ; `estimate_tokens(..) + 500`
  déborderait (panique en débogage) pour un contexte de plus de 15 Gio (inatteignable).

### Ce qui reste (après le lot C : hôte, aide, rovers, VBS, IA, moteur) : aucune route ; les services de calcul `gnss-ppp` et `gnss-ssr` (binaires à part, hors du back-office)

### Lot C, VBS et inspection (branche `travail/hub-vbs`) : 6 routes, boucle VBS, `decode_full_json`

- **`classify::decode_full_json` porté dans `c_port/`** (`c_port/src/gc_rtcm_full.c`, C23) :
  décodage complet d'une trame RTCM3 en JSON comme `rtcm_rs::MessageFrame` puis
  `serde_json::to_value` (crate rtcm-rs 0.11.0 : 108 messages, 1001 à 1304) et en-tête IGS SSR
  4076 de gnss-codec. Décodeur piloté par des tables (`c_port/src/gc_rtcm_tables.h`, 309 champs,
  593 fragments) tirées des sources de rtcm-rs par `c_port/tools/rtcm_rs_tables.py`
  (`make tables-check`) : `Parser::parse` (signe, signe et valeur absolue), `df!` (`value as dt *
  res + bias` en f64 ou en f32 comme rustc, valeur invalide → null), structures, longueur au milieu,
  suites, grilles de 16, MSM (masques, `cell_mask_id_vec`, signaux de chaque constellation), chaînes
  ISO 8859-1 (`ArrayString<31>` : caractères gardés tant que l'UTF-8 tient), chaîne UTF-8 du 1029
  (lue à l'octet `offset / 8`, comme rtcm-rs), biais 1059, 1065 (signal inconnu sans biais lu) et
  1230 ; « Corrupt », « Empty », `MsgNotSupported`, `{"error": "Incomplete" | "NotValid"}`.
  **Oracle** séparé `c_port/oracle-full/` (le vrai `decode_full_json`, le générateur de rtcm-rs,
  les encodeurs de gnss-codec) et `c_port/tools/compare_full.py` : trames du générateur (tous les
  messages), des encodeurs (1005, 1006, 1033, 1230, 4076 de chaque constellation et sorte), des
  essais de gnss-codec, d'enregistrements publics (jeux d'essai de MRTKLIB, 8 490 trames) et
  altérées (bits inversés, tronquées, allongées, numéro changé, charges au hasard, CRC faux, IGS
  au hasard, MSM aux masques pleins) : **1 000 512 cas (graines 2026, 7, 11), 0 écart**. Le Rust
  panique sur un 1059 ou un 1065 de plus de 390 biais (`ArrayVec` plein) : le C rend « Corrupt » et
  l'outil le signale (17 paniques reconnues). `c_port/Makefile` : `normes` (gcc-14, clang-18),
  `asan`, `tables`, `compare`.
- **JSON du hub** (`src/json.c`) : l'écriture du réel le plus court ratait les puissances de deux
  dont le voisin à p + 1 chiffres relit la valeur quand l'arrondi de printf ne la relit pas
  (« 5.9604644775390625e-8 » au lieu de « 5.960464477539063e-8 » pour 2^-24, relevé par l'oracle sur
  les réels f32 de rtcm-rs) : corrigé ; `compare_json.py` étendu (4 196 puissances de deux, 9 964
  réels f32 : 0 écart).
- **Inspection d'un flux** (`GET /rtcm/inspect/{mp}`, `src/routes_inspect.c`) :
  `streams::endpoint_for` (base « remote » : hôte, port `as u16`, identifiants), client NTRIP v2 de
  crates/ntrip (`src/ntrip.c`, libevent : refus des caractères de contrôle, requête, ICY 200 avec
  ligne vide reçue ou en attente, SOURCETABLE 200, HTTP/1.x, refus NTRIP 1, lignes de 8 Kio, corps
  brut ou chunked à lecture reprenable, délais de 10 s et 15 s, mêmes messages), tramage
  (`frame::Framer`), famille, en-tête MSM et bandes, décodage complet (c_port). Message d'erreur du
  caster aussi long que la ligne reçue (`mh_api_error` ne le coupe plus à 512 octets).
- **VBS** (`src/vbs.c`, `src/routes_vbs.c`) : `vbs::bases` (raisons d'exclusion, récepteur 1033 /
  document 12 / generator de la STR, bandes GPS du QC, coordonnées document / référence /
  sourcetable, écart horizontal, « live »), `render` et `sync` (base_cache.json, coordinates.json
  à la date près, erreurs io de Rust « File exists (os error 17) »…), appelé aussi par
  `castercfg::sync` ; import du document de coordonnées (tri des clés, refus, inconnues,
  transaction ; octet nul : même erreur obtenue de PostgreSQL) ; `vbsd --decide` (posix_spawn,
  masque de signaux vidé comme Command, 20 s, code de sortie et dernière ligne d'erreur, UTF-8 avec
  pertes) et `parse_decide` ; 5 routes (`status`, `bases`, import, `reload`, `decide`).
- **mh-poller : boucle VBS** (`vbs::spawn_coverage`) : fil de 30 s (VBS_ENABLE=1) qui recalcule la
  couverture quand les fichiers de vbsd changent, sur demande ou toutes les 6 h ; drapeau
  `vbs_refresh` des routes et de la surveillance automatique : fichier `.vbs-refresh` du dossier
  du caster (les deux programmes sont séparés).
- **Banc** : `fichiers_avant` (faux vbsd posé avant le démarrage : script qui rend une sortie au
  format lu par le hub, seul modèle de la salle blanche, et journalise ses appels),
  `attendre_stable` (journal d'appels identique chez les deux hubs), faux caster NTRIP (`"ntrip"` :
  script par mountpoint, commun aux deux hubs, requêtes reçues comparées requête par requête),
  `${PORT_NTRIP}`, `${PORT_FERME}`. Scénarios : `vbs_routes` (56 requêtes), `vbs_decide` (51),
  `vbs_coupe` (15), `vbs_couverture` (17 ; 5 passages de la boucle de chaque côté, appels de vbsd
  comparés un à un), `inspection` (57), `surveillance_vbs` (41) : **237 requêtes, 0 écart**,
  bases, fichiers du caster et de vbsd identiques.
- **Journal des erreurs et avertissements en base** (`reports.rs`, `src/journal.c`) : chaque
  `mh_error`/`mh_warn` d'un module du hub devient un rapport d'origine « hub » (même requête
  `reports::record`, fil d'écriture, file de 1 000, émetteur « backoffice », code tiré du fichier C,
  message expurgé, modules alerts et watch exclus). Passage complet du banc avec `error_reports`
  comparée : mêmes lignes quand les textes concordent, mais les chaînes d'erreurs de reqwest
  (« error sending request: client error (Connect): tcp connect error: … »), de sqlx
  (« error returned from database: … at line …: … ») et de lettre ne sont pas reproduites, ni
  quelques modules (`api::password`, `api::core`, `api::pairing_auto` regroupés en C dans
  `routes_comptes.c`, `routes_pairing.c`) : la table reste hors comparaison (`banc/regles.json`).
- **Surveillance automatique et drapeau `vbs_refresh`** : scénario `surveillance_vbs` (le scénario
  `surveillance` rejoué avec VBS et un faux vbsd) : 41 requêtes, 0 écart, appels de vbsd et
  vbs_coverage identiques.
- **Fuzzing** : `fuzz_rtcm` (réponse NTRIP, tramage, en-tête MSM, décodage complet, JSON : 732 979
  exécutions en 60 s) et `fuzz_vbs` (sortie de vbsd, generator, document de coordonnées relu comme
  serde_json, grille : 474 419) ; les 20 cibles de `make fuzz` : aucun défaut.
- **Banc complet** (96 scénarios, avec ce hub) : toutes les réponses identiques et bases identiques
  selon les règles du banc ; une seule différence vue, `age_s` (âge d'une base arrondi au
  dixième) de `rover_appareils` sous forte charge (deux bancs en même temps), absente au second
  passage. `make check`, `make normes` (125 fichiers, gcc 14 et clang 18), `make compare`,
  c_port `make normes` et `make asan` : propres.
- Relevé sur le Rust (non corrigé) : panique de rtcm-rs sur 1059/1065 de plus de 390 biais
  (inspection avec `full=true` : connexion coupée sans réponse) ; en profil debug, panique de
  rtcm-rs (décalage) sur un MSM de plus de 64 cellules quand la trame est assez longue ;
  `parse_decide` cherche le repère par `rest.find(frame)` (première occurrence, parfois dans le nom
  de la base : « ABCD CD … » donne le récepteur « CD   REC ») ; un passage de couverture interrompu
  par une erreur de vbsd efface quand même toutes les tuiles anciennes (couverture vide jusqu'au
  déclenchement suivant) ; `read_head` prend pour un refus 401 toute première ligne contenant
  « 401 » ; port d'une base distante tronqué en silence (`as u16` : 65 536 + N joint N) ; la limite
  de 300 trames de l'inspection n'est vérifiée qu'entre deux lectures (nombre de trames rendu
  dépendant du découpage TCP) ; import avec un nom contenant un octet nul et aucune entrée valide :
  fichiers régénérés et drapeau posé, puis 500.

### Lot C, moteur (branche `travail/hub-moteur`) : PPP, SSR, surveillance, réseau, levé absolu

21 routes de `api/engine.rs` (16) et `api/survey.rs` (5), **équivalentes prouvées**.

- **Ce qui tourne où.** Les calculs (PPP temps réel `gnss-ppp live`, combinaison SSR `gnss-ssr`,
  levé absolu `survey::run`, lignes de base et ajustement réseau `rtk`) sont faits par les services
  `gnss-ppp` et `gnss-ssr` (`crates/hub/src/bin/gnss_ppp.rs`, `gnss_ssr.rs`), **pas par le
  back-office** : `survey::run` est lancé par `gnss_ppp.rs`, jamais par `backoffice.rs` ni le
  poller. Les routes lisent ce que ces services écrivent (`base_ppp_state`, `base_ppp`,
  `ssr_state`, `ssr_source_state`, `ssr_source_daily`, `ginan_state`, `base_network`,
  `base_rtk_links`, `abs_surveys`) et règlent `ssr_config`, `ssr_sources`, `watch_config` : elles
  ont leur sens sans ces services, qui restent à porter avec les autres binaires (`gnss-*`). Le levé
  absolu télécharge en plus les produits IGS : hors du banc (aucune connexion extérieure).
- **Code** : `src/routes_engine.c` (PPP, surveillance, réseau), `src/routes_ssr.c` (configuration,
  sources, sourcetable), `src/routes_survey.c` (levés, antennes), `src/sourcetable.c` (lecture de la
  sourcetable d'un caster SSR : `ntrip::fetch_sourcetable`, `read_head`, `read_sourcetable_body`,
  `parse_str_line` ; analyse pure et incrémentale, transport libevent propre à la requête, TCP ou
  TLS par bufferevent_openssl, délais du Rust : connexion 10 s, TLS 10 s, en-têtes 15 s, corps 60 s,
  délai global de la route 30 s ; la connexion à la base est rendue pendant l'attente),
  `src/antex.c` (`ppp::load_antex` + `receiver_names` sur le port C `ge_parse_antex`, chargé une
  fois comme le `OnceLock` du Rust), `src/engine_pur.c` (comptes réservés `SSR_RESERVED_ACCOUNTS`,
  `check_auth_env`, `RefFrame::parse`, `ppp::frame_of`, désormais commun avec `rover_bases.c`),
  `src/engine.h`. 50 requêtes reprises mot pour mot (`make sql-rust-check` : 536) ; les requêtes
  des macros `set!` (`concat!`) sont écrites en littéraux concaténés, comme `bases_w`.
- **Lecteur des corps** : `mh_field.null` distingue un champ absent d'un `null` explicite
  (`#[serde(deserialize_with = "double_option")]` de `ginan_orbit_mountpoint`).
- **Banc** : faux casters SSR communs aux deux hubs (`FauxSourcetable`, un port par comportement,
  `"sourcetable": true`, `${PORT_ST_<mode>}`, `${PORT_FERME}`) : la requête NTRIP reçue est renvoyée
  dans une ligne STR « ECHO » et donc comparée ; AC du banc (`SSR_TLS_CA_FILE`) pour le cas TLS.
  Scénarios ajoutés : `moteur_ppp` (57 requêtes), `moteur_surveillance` (50), `moteur_ssr` (76),
  `moteur_sourcetable` (51, dont les délais de 10, 15 et 30 s), `leve_absolu` (65) : **0 écart,
  réponses et bases identiques**. Masques d'horloge seulement : `updated_at` de `base_network`
  (posé à `now()`, la route ne prend que les stations de moins de 10 minutes), dates des levés
  créés par la route (`created_at`, `starts_at`, `ends_at`, `updated_at`), seconde dans la clé
  d'alerte `network:adopt:<base>:<s>`.
- **Oracle** (`oracle-gnss`, commandes `antex`, `str`, `streams`, `frame`, `reserved` ;
  `tools/compare_gnss.py`, famille `moteur`) : noms d'antennes de dossiers ANTEX tirés au hasard
  (fichier principal absent ou dossier, autres `*.atx`/`*.ATX`, fichiers cachés, octets non UTF-8,
  fichiers tronqués), lignes STR et flux classés, repère, comptes réservés : voir le compte rendu
  de `make compare-gnss` : famille `moteur` 25 102 cas (graine 20261120), 0 écart ; total 45 380 cas, 0 écart. Fonction privée recopiée à l'identique dans l'oracle :
  `engine::str_category` et le tri de `ssr_sourcetable` (module `api::engine` privé).
- **Fuzz** : `fuzz_engine` (réponse d'un caster lue d'un coup et par morceaux de tailles tirées :
  mêmes résultats exigés ; lignes STR, flux classés, comptes réservés, repère, ANTEX).

#### Écarts C voulus (lot C, moteur)

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| Sourcetable en TLS : autorités | webpki-roots + `SSR_TLS_CA_FILE` | autorités du système + `SSR_TLS_CA_FILE` | comme le SMTP ; le banc vérifie le chemin réussi avec l'AC du banc |
| Sourcetable en TLS : messages d'échec de négociation | rustls | OpenSSL (« TLS : … ») | textes propres aux bibliothèques, non comparés ; fin de flux TLS sans close_notify rendue avec le message de rustls |
| Nom de caster refusé par `ServerName` | règles de rustls-pki-types | règles d'OpenSSL (`SSL_set1_host`) | cas limite non comparé |
| Échec de résolution DNS du caster SSR | « failed to lookup address information: … » | même texte (gai_strerror) | non rejoué au banc (aucune résolution extérieure) |
| ANTEX : égalité des chemins (`p != main`) | `Path::eq` (composants) | chemins normalisés (« // », « . », « / » final) | cas limites (lien, `..`) non comparés ; fichier de plus de 256 Mio ignoré |

#### Défauts du Rust relevés (décrits, non corrigés)

- **`PATCH /ppp` applique à moitié** : `rtk_max_km` et `rtk_neighbours` sont vérifiés après
  l'écriture des champs précédents (sans transaction) ; un 400 laisse `ppp_mountpoint`,
  `ppp_interval_s`… modifiés (scénario `moteur_ppp`, « rtk_max_km hors bornes après écritures »).
  Le C reproduit.
- **`GET /ppp/bases/{mp}/history?hours=NaN`** : `f64::clamp` garde le NaN, PostgreSQL refuse
  `make_interval(secs => NaN)` : 500 au lieu de 400 (reproduit).
- **`PATCH /ssr/sources/{id}`** : une écriture par colonne, sans transaction ; un échec en cours de
  route (nom déjà pris, octet nul dans `notes`) laisse les colonnes précédentes modifiées.
- **`POST /bases/{mp}/surveys`** : contrôle « levé déjà en cours » et insertion sans verrou : deux
  demandes simultanées créent deux levés.
- **`GET /antex/antennas`** : la liste est lue une fois pour toute la vie du processus (`OnceLock`) :
  un fichier ANTEX ajouté ensuite, ou absent au premier appel, n'est vu qu'au redémarrage
  (reproduit ; scénario `leve_absolu`, « chargées une fois »).

#### Ce qui reste (après le lot C : hôte, aide, rovers) : 28 routes, et des tâches de fond (liste d'avant)

### Lot C : page Aide (`/aide`, `/help`) et rendu Markdown

- **Rendu Markdown** (`src/markdown.c`, `src/markdown.h`) : portage en C23 de pulldown-cmark 0.12.2
  (version du Cargo.lock racine), restreint aux options du hub (`Options::ENABLE_TABLES` seul, sans
  la fonctionnalité simd) : premier passage des blocs (conteneurs, listes serrées ou lâches,
  continuation paresseuse, code clôturé et indenté, HTML de types 1 à 7, titres ATX et Setext,
  règles, définitions de liens, tables GFM avec alignements et `\|`), résolution paresseuse des
  éléments en ligne au fil des événements (code, autoliens, HTML en ligne, liens et images en ligne
  et par référence, emphase par l'algorithme des délimiteurs, sauts de ligne durs), écriture et
  échappement de `html.rs` et de pulldown-cmark-escape. Mêmes garde-fous que le Rust (32
  parenthèses, 2^18 cellules complétées, plafond d'expansion des références, gardes du HTML en
  ligne, bornes inférieures de la pile d'emphase) : temps linéaire mesuré sur 27 entrées
  pathologiques de 200 000 motifs (temps égal au Rust). Aucune récursion ; mémoire de travail
  plafonnée (`MH_MD_MEM_MAX`, abandon par `longjmp` vers la seule sortie), sortie plafonnée par le
  `mh_buf`. Tables (`src/md_tables.h`, `make markdown-tables`) : entités et ponctuation tirées des
  sources de pulldown-cmark, repliement de casse d'unicase 2.10 (étiquettes de liens) produit par
  l'oracle.
- **Oracle** `oracle-markdown/` (projet Cargo séparé, `[workspace]` vide, Cargo.lock tiré du
  Cargo.lock racine, `make oracle-markdown` = `cargo build --offline --locked --release`) :
  `render`, `batch` (lots), `pages` (pages complètes : gabarit de help.rs recopié, vérifié contre
  le VRAI hub Rust au banc par `tools/verif_aide_banc.py` : `/aide` 166 132 octets et `/help`
  136 345 octets identiques), `fold`.
- **Différentiel** (`make compare-markdown`, `tools/compare_markdown.py`, générateur à graine fixe :
  fragments CommonMark et GFM, imbrications, cas limites, UTF-8 multioctet, tabulations, `\r\n` et
  `\r`, entités, soupe de caractères spéciaux) : les trois documents réels du manuel et leur
  concaténation (0 écart) ; 1 300 000 documents aléatoires (graines 2026 — celle de `make
  compare-markdown` —, 7, 1, 2, 3), **0 écart** ;
  corpus de fuzzing en UTF-8 valide, 0 écart.
- **Route** `src/routes_help.c` : `MH_MANUEL_DIR` (copie de `docs/manuel`, défaut
  `/usr/share/rtkc-hub/manuel`) lu au démarrage (`mh_help_load` dans `main.c`, comme
  `OnceLock`) ; fichier absent ou pas en UTF-8 valide (`include_str!` l'exige) : refus de démarrer.
  Sommaire (`help::toc`) et gabarit (`tools/pages_rust.py`, `PAGE_HELP_*`, `make pages-check`).
- **Essais** : `tests/test_markdown.c` (`make check`), `fuzz/fuzz_markdown.c` (`make fuzz`, entrée
  arbitraire, rendu déterministe, UTF-8 valide conservé), banc `aide` (13 requêtes, 0 écart). Banc complet rejoué avec ce hub (85 scénarios, 2 873
  requêtes) : 2 872 identiques ; les deux seuls écarts, sans lien avec l'aide (ordre des alertes de
  `fond_purge_invalide`, numéros de session de `suivi_rovers` : courses des tâches de fond), ont
  disparu au second passage (0 écart).
- Relevé sur le Rust (non corrigé) : `help::toc` appelle `anchor.take()` dans le motif du `if let`
  — l'ancre ne vaut que pour la ligne qui suit immédiatement, une ligne vide entre `<a id>` et le
  titre l'efface, et la branche `else if !l.is_empty()` est sans effet. Particularités de
  pulldown-cmark reproduites telles quelles : la limite de 1 000 « points de code » d'une étiquette
  de lien compte les octets non ASCII et ignore les caractères ASCII ; `min_hrule_offset` de
  `LineStart` mélange une position relative et une absolue.

### Ce qui reste (après l'étape 3d) : 61 routes (63 moins l'aide), et des tâches de fond

- **Banc complet à rejouer** (arrêt demandé) : le dernier passage complet (82 scénarios, 2 839
  requêtes, 2 832 identiques) ne montrait que des écarts de colonnes `notified_at` (remises hors
  comparaison depuis), des clés d'alerte horodatées dans `surveillance` (masquées depuis) et un
  rechargement du caster attribué à une autre requête dans `temps_reel` (course avec la boucle de
  la minute, à confirmer) ; à rejouer en entier avant de marquer l'étape 3d prête.
- **Moteur GNSS** (`engine` : 16, `survey` : 5) : en cours (lot C, moteur) ; `rover_ppk`,
  `POST /rover/rinex`, `GET /bases/{mp}/rinex` faits au lot C (rovers) ; `GET /rtcm/inspect/{mp}`
  fait au lot C (VBS, inspection).
- **Passerelle WebSocket des rovers** : faite au lot C (rovers), voir plus haut.
- **TLS** (`tls.rs` : création et renouvellement de l'AC et du certificat) : fait le 28/11/2026
  (voir « AC du hub et certificat 8443 »). Hôte, DNS et casters publics, aide (`/aide`, `/help`) :
  faits au lot C (ci-dessus).
- `POST /ai/ask` (fournisseur d’IA, budget). VBS (`status`, `bases`, import des coordonnées, `reload`,
  `decide`) : fait au lot C.
- **mh-poller** : boucle VBS et journal des avertissements en base : faits au lot C (les textes des
  chaînes d'erreurs de reqwest et sqlx ne sont pas reproduits : `error_reports` hors comparaison).

### Étape 2, fin (PR #286) : séries, statistiques, rovers, modération, VPN, inscription

- **Requêtes reprises mot pour mot** : `tools/sql_rust_extract.py` recopie depuis le source Rust
  (fonction, rang du littéral, constantes de `format!`) les 63 requêtes des nouvelles routes dans
  `src/sql_rust.h` ; `make sql-rust-check` (dans `make check`) refuse un en-tête qui ne suit plus le
  Rust. Une requête de plus de 4 000 octets (au-delà de ce que C23 garantit pour un littéral) est
  rendue en tableau constant, passé par `mh_qa` (un pointeur ne compile pas) : `rovers::stats`.
- **Paramètres typés comme sqlx** (`mh_qt` avec les OID : bool, int4, int8, text, float8, jsonb) :
  PostgreSQL ne déduit plus le type (`'hours', $1` dans `json_build_object`).
- **Extracteurs** : `Query` lit aussi `f64` (grammaire et messages de `f64::from_str` : `inf`,
  `NaN`, `1e`, `.5`…) et `u64` ; `Body<Value>` (`mh_body_value`) ; `f64` obligatoire dans un corps.
- **Routes** (`src/routes_series.c`, `routes_stats.c`, `routes_rovers.c`, `routes_vpn.c`,
  `routes_register.c`, `outils_routes.c`, `vpn.c`) : séries d'une base (QC, ciel, RTK, hybride,
  réseau, positions), monitoring, statistiques (réseau, base, export CSV, analyse RTCM), carte des
  rovers, alertes (liste, acquittement), `/metrics` (réels écrits comme `Display` de Rust), rovers
  (liste, détail, statistiques, coupure), modération (signalements, blocages avec `prefix_contains`
  et adresses protégées, levée, journal), tunnel WireGuard (clés x25519 par OpenSSL, fichier des
  pairs, retour à l'état précédent), inscription et télémétrie (quota par adresse, jeton argon2),
  relais (liste, création, modification, suppression ; `transform::Rules` lu comme serde :
  `deny_unknown_fields`, `[f64; 3]`, `BTreeSet<u16>`, `BTreeMap<u16, u32>` aux clés en texte,
  `Rules::validate`, puis réécrit comme `serde_json::to_value`).
- **mh-poller** : coupure des sources hors tunnel (`WG_ENABLE=1` : `/drop`, alertes `vpn:outside:*`
  levées et résolues), sondes VBS (`vbs::track_probes`). La distance reprend `gc_haversine_km` du
  port C de gnss-codec (`c_port/src/gc_geo.c`, fichiers identiques à la branche `travail/c-port`).
- **Banc** : étape `fichiers_hub` (fichiers du dossier de chaque hub : `WG_DIR/server.pub`, dossier
  qui fait échouer une écriture), `fichiers_compares` et `masques_fichiers` (fichier des pairs
  comparé, clés masquées), `masques_texte` (clés tirées au hasard dans une réponse), contrôles
  `DO $$ … RAISE EXCEPTION` dans chaque base. Scénarios `series` (231 requêtes), `statistiques`
  (113), `rovers` (113), `vpn` (38), `vpn_desactive` (12), `inscription` (92), `relais` (72),
  `poller_vpn_vbs` (11) : **682 requêtes, 0 écart**, bases, fichiers du caster et requêtes POST au
  caster identiques.
- Banc complet (42 scénarios, 1 387 requêtes, oracle des QR codes compris) : 0 écart.
- Fuzzing : `fuzz_query` (f64, u64), `fuzz_serde` (`Body<Value>`, `f64` obligatoire, `Rules`),
  `fuzz_castercfg` (`prefix_contains`) ; `make check`, `make normes` (64 fichiers) propres.

### Étape 2, suite (PR #283) : écritures des bases

Fait : création, modification, action groupée, état, archivage, identifiants de source des bases,
création des bancs (`src/routes_bases_w.c`), et leurs suites vers le caster : `castercfg::sync`
(fichiers réécrits, rechargement) dans la réponse, et `caster_followup` détachée (`src/fond.c` :
un fil compté par suite, attendu à l'arrêt) qui relit `/net` et coupe par `/drop` la source d'une
base mise en quarantaine ou archivée. `/net` est lu comme serde (`mapi::NetSession`, champs typés,
`src/mapi.c`). Lecteur des corps (`src/serde.c`) étendu : `Option<f64>`, `Option<i32>`,
`Option<Vec<String>>`, `Option<serde_json::Value>`, sous-structures (`BulkBody.set`,
`filter: Option<ListQuery>`), chemins de serde_path_to_error au caractère près (`set.qc_enabled`,
`mountpoints[1]`, `decipede.a[0]`, segment `?` d'une clé illisible, limite de récursion 128).

Banc : `secrets` (un mot de passe tiré au hasard par chaque hub est vérifié dans SA base et dans
SON source.auth, empreinte SHA-512 crypt recalculée par openssl), règles par scénario
(`lignes_comparees`, `masques_regex` y compris dans un jsonb, `colonnes_fond`, `json_fond`),
`attente_caster_s` (suite détachée). Scénarios `bases_creation` (74 requêtes), `bases_modification`
(60), `bases_etat` (68) : 0 écart, bases et fichiers du caster identiques, coupures identiques.

### Étape 2, suite (PR #283) : sessions, poller, temps réel

- **Sessions** (`src/routes_sessions.c`) : `GET /sessions`, `DELETE /sessions/{caster_id}`.
- **mh-poller** (`src/poller.c`, `src/poller_main.c`) : programme à part, lancé par mh-backoffice
  après la première génération des fichiers du caster (comme `poller::spawn_all`), chemin dans
  `MH_POLLER`. Collecte des sessions toutes les 5 s (sessions ouvertes, fermées, numéro réutilisé,
  genres `hub`/`vbsd`/`vbs_upstream`, empreinte des comptes de rover, trafic par minute, présence des
  bases, signalements par adresse, alerte `caster:down`) ; à la minute : bases proxy des sourcetables,
  positions 1005 (`/rtcm`, ECEF → latitude/longitude/hauteur par la même libm que le Rust),
  `castercfg::sync` (rechargement retenté), bases locales muettes, services du hub. « Rechargement
  en attente » partagé entre les deux programmes par un fichier du dossier du caster, sous verrou
  fcntl. Les événements temps réel du poller (`live`, `rover_flag`) partent par NOTIFY.
- **Temps réel** (`core::ws`) : mise à niveau (mêmes refus et textes qu'axum), WebSocket dans le fil
  réseau, événements lus par LISTEN `hub_events` (alertes des routes, du poller), filtrés pour un
  propriétaire (`event_visible`).
- Banc : le hub C tourne avec son poller dans tous les scénarios ; toutes les requêtes POST reçues
  par chaque faux caster sont comparées une à une (rechargements retentés compris) ; étapes
  `pause_jusqua_s`, `caster_fichiers` (réponses du faux caster changées en cours de route),
  `ws_ouvrir`, `ws_envoyer`, `ws_fermer` (client WebSocket). Scénarios `collecte` (32 requêtes) et
  `temps_reel` (38) : 0 écart.

### Étape 2, suite (PR #283) : SMTP chiffré et identifiants (écart connu comblé)

`src/mail.c` envoie comme `AsyncSmtpTransport::from_url` de lettre 0.11.23 : lecture de l'URL
(schéma, identifiants décodés, port par défaut 25/587/465, nom de l'EHLO dans le chemin, `tls=`),
STARTTLS exigé ou opportuniste, `smtps://`, AUTH PLAIN puis LOGIN (défis « Username: »/« Password: »),
et les mêmes abandons (avec ou sans QUIT, comme `try_smtp!`). Banc : faux serveur SMTP à options
(mécanismes annoncés, STARTTLS, smtps, refus) ; dialogue comparé commande par commande, identifiants
tirés au hasard, vérifiés puis masqués ; 13 scénarios `courriel_smtp_*` : 0 écart.

### Écarts connus ajoutés (C plus strict ou non comparés)

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| Adresse de courriel hors du sous-ensemble (nom entre guillemets, formes obsolètes, blancs dans l'adresse, domaine Unicode ou entre crochets) | lettre l'accepte | refusée, journalisée | grammaire RFC 2822 complète et IDNA non reprises ; `compare_mail.py` : 8 cas sur 1 558 |
| Autorités de confiance du TLS SMTP | webpki-roots (liste de Mozilla compilée dans lettre) | autorités du système (OpenSSL, `/etc/ssl/certs`, liste de Mozilla sous Ubuntu) | le banc ne peut pas faire confiance à une autorité d'essai côté Rust : refus comparés (certificat inconnu des deux), réussite essayée pour le C seul (`make essai-smtp-tls`) |
| `SMTP_URL` avec un hôte encodé (`%`), IPv6 entre crochets | lu par la crate url | refusé, journalisé | formes que la configuration du hub n'emploie pas |
| Réel JSON à plus de 17 chiffres ou d'exposant extrême lu depuis PostgreSQL | relecture inexacte de serde_json | même relecture inexacte (reproduite) | sans objet : mêmes octets |
| Message d'erreur de `caster_reload` pour une erreur de base ou de disque | texte de sqlx / io | texte de libpq / strerror | jamais rencontré au banc |
| Réponse de `/net`, `/sourcetables`, `/rtcm` avec une clé en double dans une session ou une entrée | refusée (serde : duplicate field) | la dernière gagne | lecture par une valeur JSON puis contrôle des types ; le caster n'émet jamais de doublon |
| Réponse de `/net` illisible | message de serde dans l'alerte `caster:down` | « invalid caster /net response » | message seulement ; même alerte, même instant |
| Heure UTC d'une GGA dont l'octet 2 ou 4 coupe un caractère UTF-8 (`rovers::parse_utc`) | **panique** (tranche de `&str`) : la tâche du poller s'arrête | « pas d'heure », le suivi continue | défaut du Rust (relevé par l'oracle, `compare_rovers.py`), à corriger côté Rust |
| Fenêtres du suivi d'un rover (GGA, compteurs, sauts) | sans borne | 4 096 éléments au plus, le plus ancien retiré | borne mémoire ; une GGA par tour de 5 s : 120 sur 10 minutes |
| `class_seconds` d'un rover : classes à égalité de durée | `dominant_class` = la dernière dans l'ordre d'un HashMap (au hasard) | la plus petite dans l'ordre de l'énumération | non déterministe côté Rust ; l'oracle signale les égalités (« tie ») |
| Jeton `ai1` déjà vérifié | gardé 60 s en mémoire (compte désactivé ou échu pendant ces 60 s : encore accepté) | argon2 vérifié à chaque requête | refus immédiat ; même réponse hors de cette fenêtre |
| Entier d'une chaîne de requête qui déborde avant un caractère invalide (`9…9x`) | « number too large » | idem depuis #287 (avant : « invalid digit ») | lecture comme `core::num` : arrêt au premier débordement |
| Scénarios courts du banc | `caster:down` levé au 2ᵉ échec de collecte (≈ 5 s) | idem | course de quelques ms entre les deux pollers sur un scénario de moins de 10 s : attente de 12 s ajoutée (`attente_s`) aux scénarios courts et à `rovers_public` ; `comptes_sans_connexion` (#278) peut encore la montrer (rejoué : 0 écart) |
| Clé `WG_*` ou `VBS_*` d'environnement en octets non UTF-8 | ignorée (`std::env::var` échoue) | lue telle quelle | variables écrites par l'installation, en ASCII |
| Requête SQL de plus de 4 000 octets | littéral | tableau constant (`mh_qa`) de `src/sql_rust.h` | limite des littéraux garantie par C23 (`-Woverlength-strings`) ; même texte, vérifié par `make sql-rust-check` |
| Trame ou message WebSocket reçu de plus de 1 Mio | accepté jusqu'à 16 et 64 Mio | connexion fermée | borne mémoire ; le client n'envoie que des pings |
| Connexion LISTEN perdue | rouverte toutes les 5 s | idem ; la reconnexion (connexion libpq bloquante) se fait dans le fil réseau | base locale : instantané |
| Requêtes POST au caster faites par les tâches de fond | rechargement retenté toutes les 60 s | idem (mh-poller) | **comparées une à une** depuis #283 (toutes les requêtes POST reçues par chaque faux caster) |
| `stream-advice` : signal de 3 octets dont l'octet 2 coupe un caractère (« aé ») chez la station ou une voisine (#3b) | **panique** (`c[..2]`) : connexion coupée sans réponse | signal écarté, constats rendus | défaut du Rust (relevé au banc), à corriger côté Rust ; scénario avec « éa » (sans panique) comparé |
| `PUT /station/metadata` avec `HUB_ANTEX`/`PPP_ANTEX` (#3b) | type d'antenne vérifié dans l'ANTEX IGS (`antenna_unknown`) | non vérifié (accepté) | lecture ANTEX (gnss_engine::products::parse_antex) non portée ; le banc tourne sans ANTEX |
| Réponse directe (413, garde) avant la lecture du corps (#3b) | hyper lit et jette le reste puis ferme | idem depuis #3b : fermeture différée (2 s au plus, `ST_LINGER`) ; avant, fermeture immédiate et réponse perdue en TLS | relevé par le banc en HTTPS |
| HTTPS des stations : AC et certificat (#3b) | `tls::ensure` crée l'AC et réémet le certificat (rcgen) | **comblé le 28/11/2026** : `mh_tls_ensure` (src/tls.c) fait de même | le banc pose toujours une AC d'essai commune (openssl), reprise sans réémission par les deux hubs |
| Date RFC 3339 avec seconde intercalaire (« :60 ») dans un instantané (#3b) | horodate (depuis le lot 7) : lue 59,999999999 | idem (lot 7 ; avant : 59 s + 10⁹ ns, comme chrono) | jamais écrit par PostgreSQL (`to_jsonb` d'un timestamptz) |
| Expiration des invitations et des demandes d'appairage (#3b) | tâche du back-office chaque seconde | mh-poller chaque seconde (`mh_pairing_expire`) | même requête, alertes `pairing:*` résolues |
| Plan de mises à jour dont une date déborde de chrono après le décalage (#3c) | **panique** (`DateTime + Duration`) : connexion coupée sans réponse | 500, transaction annulée | défaut du Rust, dates de l'an 262 142 seulement |
| Entier de plus de 2⁶³ − 1 lu depuis `Content` (`min` d'un lot, réglages Decipede `as_u64`) (#3c) | accepté (u64) | relu en réel par jansson : refus ou valeur par défaut | jansson ne garde pas les entiers au-delà d'i64 ; jamais envoyé par l'interface |
| Clé en double dans un objet imbriqué relu comme `Content` (lot d'un plan) (#3c) | « duplicate field » | la dernière gagne | objet relu par jansson ; corps produit par l'interface |
| `GET /search` : `to_lowercase` des lignes de la sourcetable (#3c) | Unicode complet | `towlower` (locale C.UTF-8) | identique pour les écritures latines ; formes à plusieurs caractères (ß majuscule…) non reprises |
| Cache de 30 s de l'agent réseau (`fleet::compute`, rafraîchi par `fleet::tick`) (#3d) | en mémoire du processus | fichier `<CASTER_CONFIG_DIR>/.fleet-cache.json` (horloge monotone), partagé par mh-backoffice et mh-poller | les deux programmes sont séparés ; même calcul rendu dans la même fenêtre de 30 s |
| Notification webhook ou Telegram redirigée (3xx) (#3d) | reqwest suit jusqu'à 10 redirections | non suivie : échec, nouvel essai | adresses de webhook directes ; échec visible au journal |
| Autorités de confiance du TLS des notifications (#3d) | rustls avec les racines de webpki | autorités du système (OpenSSL) | comme l'envoi SMTP ; Telegram (`api.telegram.org`) jamais joint au banc (aucune requête extérieure) : chemin non comparé |
| Propriétaires en échec dans un passage de `notify_owners` (#3d) | sans borne | 64 suivis par passage, 512 mis de côté | borne mémoire ; au-delà, l'envoi est retenté au passage suivant |
| `GET /agent/brief` : `error_reports_24h` (#3d) | contient les avertissements du hub Rust lui-même (`reports.rs`) | ceux du hub C depuis le lot C (`journal.c`) | textes des chaînes d'erreurs de reqwest et sqlx non reproduits : masqué au banc |
| Appareils reliés par la passerelle WebSocket dans `watch_once` (#3d) | suivis (`gateway_device_of`) | ignorés | passerelle non convertie |
| `config.json` Decipede : `If-None-Match` (#3c) | etag du corps | idem | non rejoué au banc : le corps contient le jeton de réseau, propre à chaque hub |
| Vérification d'un accès DNS chez le fournisseur (lot C) | reqwest + rustls (racines de webpki), délai de 7 s par requête | client libevent + OpenSSL (autorités du système), délai de 7 s par requête et par opération d'entrée-sortie, 15 s en tout | adresses fixes (api.cloudflare.com, eu.api.ovh.com) jamais jointes au banc ; chemin essayé en C contre un faux fournisseur local (`test_dns`) |
| Contrôleurs locaux de l'hôte et rapport de redondance : entier au-delà de i64 (révision, génération, octets libres) (lot C) | u64 de serde_json | relu en réel par jansson : refusé (contrôleur « indisponible ») | les contrôleurs bornent à 2⁵³ − 1 ; `memory_mib` du corps, lu par le lecteur des corps, reste exact |
| Contrôleur local : réponse reçue en plusieurs morceaux (lot C) | lecture par `read` de 512 octets | morceaux de 512 octets pris dans le tampon de libevent | même règle (une ligne, 4 Kio au plus) ; seul le découpage du noyau diffère |
| Réponse du fournisseur DNS : entier au-delà de i64 (heure OVH, `total_count`) (lot C) | u64 de serde_json | relu en réel par jansson : refusé | le fournisseur rend de petits entiers |
| Sortie de `vbsd --decide` (lot C, VBS) | lue sans borne | 16 Mio par flux au plus, sinon erreur | borne mémoire ; vbsd rend quelques lignes |
| Drapeau `vbs_refresh` (lot C, VBS) | AtomicBool en mémoire du back-office | fichier `.vbs-refresh` du dossier du caster, posé par mh-backoffice ou mh-poller et relevé par mh-poller | deux programmes séparés ; dossier non inscriptible : demande perdue (recalcul au changement des fichiers ou après 6 h) |
| Grille de couverture (lot C, VBS) | sans borne (un pas nul ne finit jamais) | 4 millions de points au plus, sinon passage refusé (« mémoire ») | borne mémoire et temps |
| Calcul de couverture en cours à l'arrêt (lot C, VBS) | tâche abandonnée | interrompu avant l'appel suivant de vbsd | mêmes lignes déjà écrites |
| `decode_full_json` : 1059/1065 de plus de 390 biais (lot C) | **panique** de rtcm-rs (ArrayVec plein) : connexion coupée sans réponse | « Corrupt » | défaut de rtcm-rs ; reconnu par l'oracle (`compare_full.py`) |
| `decode_full_json` en profil debug : MSM de plus de 64 cellules sur une trame assez longue (lot C) | panique (décalage hors plage) du hub de débogage ; « Corrupt » en profil release | « Corrupt » | le banc tourne le hub Rust de débogage : cas non rejoué ; l'oracle (release) le compare |
| Inspection, client NTRIP (lot C) | TCP_NODELAY posé | non posé (aucun appel de socket hors de libevent) | sans effet sur ce qui est lu |
| Inspection : nom d'hôte d'une base distante introuvable (lot C) | « failed to lookup address information: … » (to_socket_addrs) | même texte (gai_strerror de getaddrinfo) | non rejoué au banc : aucune requête DNS |
| Inspection : fil de travail (lot C) | tâche asynchrone | fil de travail occupé jusqu'à `seconds` (15 s au plus) plus les délais de connexion et d'en-têtes | les fils de travail du hub C sont plusieurs |
| Journal des avertissements (lot C) | textes de reqwest, sqlx, anyhow en chaîne | textes du hub C (libevent, libpq) | `error_reports` hors comparaison au banc |

## Lot 7 : entrée dans le dépôt final, alignée sur le Rust de `main` (27/11/2026)

La branche du hub (`travail/hub`, labo) partait d'un `main` plus ancien. Fusionnée dans le `main`
du dépôt final (après les lots 1 à 4), elle est alignée sur le Rust qui y tourne :

- **Moteur partagé** (`c_port/engine`, `c_port/src`) : la branche ramenait le moteur d'avant #272 et
  sans les corrections du lot 2 ; c'est la version de `main` qui est gardée (aucun fichier de
  `c_port` modifié, sauf `c_port/Makefile` : cibles `*-full` de la partie servie au hub, et
  `gc_rtcm_full.c`, qui lit le JSON avec jansson, gardé hors de `libgnss_codec.a`).
- **horodate remplace chrono** (`crates/horodate`) : mêmes formats, sauf la seconde intercalaire
  (« :60 »), lue 59,999999999 (fraction ignorée) au lieu de 59 s + 10⁹ ns. Les quatre lecteurs du C
  (`chrono.c`, `host.c`, `poller.c`, `station.c`) suivent ; les oracles appellent horodate.
  Défaut du C corrigé au passage : l'instant envoyé à PostgreSQL (`mh_chrono_pg`) tronquait vers le
  bas ; sqlx (time, comme chrono avant lui) tronque vers zéro les microsecondes depuis 2000 (écart
  d'une microseconde avant 2000 pour une fraction plus fine que la microseconde).
- **Bases mises de côté par le service VRS** (`VRS_BASES_ECARTEES`, castercfg.rs) : lignes STR
  marquées « no-near » à chaque rendu de la table du caster (`mh_mark_set_aside`) ;
  `compare_castercfg.py` : famille `mark_set_aside`.
- **lettre 0.11.24 et email-encoding 0.4.3** (correctifs de sécurité) : en-têtes (pas de nouvelle
  ligne devant des blancs seuls), corps à coder s'il tient un NUL ou un CR nu ; SMTP : seul un CRLF
  finit une ligne de réponse, chaque morceau lu en UTF-8 valide, 100 000 octets par réponse (plus de
  borne par ligne), code de 2 à 5, réponse réduite au code admise, codes de lignes différents
  refusés, extensions de l'EHLO lues par mots séparés de blancs Unicode sur toutes les lignes,
  rien ne doit suivre la réponse à STARTTLS (injection), DATA attend un 3xx et la fin du message un
  2xx (sinon fin sans QUIT), toute réponse positive à MAIL et RCPT, PLAIN choisi avant LOGIN et
  jamais de défi pour PLAIN, dix défis au plus, points doublés après un CR ou un LF nu, fin
  « .\r\n » après un CRLF, TCP_NODELAY. Banc : 12 scénarios `courriel_smtp_*` de plus (faux SMTP à
  réponses brutes) ; `compare_mail.py` : famille « email-encoding 0.4.3 ».
- **lettre 0.11.26 et email-encoding 0.4.4** (correctifs de sécurité, Cargo.lock du hub Rust depuis
  le 10/12/2026 ; écarts relevés par `make banc` le 13/12/2026 : 34 écarts dans 16 scénarios, dont
  31 venus de lettre) : en-tête `MIME-Version: 1.0` après Content-Transfer-Encoding et avant Date
  (lettre 0.11.25) ; dans le sujet, les caractères de contrôle autres que la tabulation (DEL
  compris) sont codés en RFC 2047 ; URL SMTP refusée si elle porte un fragment (« # »), un paramètre
  autre que `tls` ou deux fois `tls` (lettre 0.11.24 les ignorait) ; mots-clés de l'EHLO et
  mécanismes d'AUTH lus sans tenir compte de la casse ASCII (un « starttls » annoncé en minuscules
  était ignoré : le hub C envoyait en clair là où le Rust tente STARTTLS). Inchangés et vérifiés :
  passage du corps en CRLF, lecture des réponses, ClientCodec, adresses (le sous-ensemble du C reste
  plus strict que lettre 0.11.26 : littéraux d'adresse et domaines Unicode toujours refusés), règle
  d'email-encoding 0.4.4 sur les lignes vides (sans effet : le pliage n'est jamais permis en début
  de valeur). C plus strict, en plus : URL SMTP refusée si elle contient un caractère de contrôle
  (l'analyseur d'URL ôte CR, LF et tabulations ; le C enverrait sinon un nom d'EHLO sur plusieurs
  lignes) et, dans le nom de l'EHLO, un caractère que l'analyseur coderait ou un segment « . » ou
  « .. » qu'il réduirait. L'oracle (`oracle/`) suit lettre 0.11.26 ; `compare_mail.py` : 1 779 cas,
  0 écart (1 725 avec le C d'avant). Essai `test_mail_smtp` (dans `make check` et `make valgrind`).
  Banc : 5 scénarios de plus (`courriel_smtp_url_parametre_inconnu`, `courriel_smtp_url_tls_double`,
  `courriel_smtp_url_fragment`, `courriel_smtp_starttls_minuscules`, `courriel_smtp_auth_minuscules`),
  tous en écart avec le C d'avant ; `courriel_smtp_requis_sans_starttls` perd son « ?x=1 », qui
  ferait maintenant refuser l'URL avant ce que le scénario essaie.
- **Corpus du fuzzing** hors de Git (produits par `make fuzz`, rejoués par `make compare`).
- `make valgrind` : les essais sous valgrind, toute fuite comprise (état gardé par la passerelle
  WebSocket libéré à l'arrêt : `mh_gw_free_all`) ; `test_dns` ignore SIGPIPE comme le hub.
- Banc : `banc.py migrations` ne tournait plus (variable d'un scénario reprise par erreur) ;
  `banc.py demarrage` lançait le hub C sans mh-poller (où tourne la surveillance depuis l'étape 3d :
  `base_watch` manquait) et laissait 0,5 s au premier passage de la minute : mh-poller lancé, et
  attente du premier passage (une ligne de `base_watch` par base, 30 s au plus) au lieu du délai
  fixe. Rien n'est relâché : la comparaison des bases est la même.
- Résultats (27/11/2026) : banc 120 scénarios, 4 082 requêtes, 0 écart ; migrations et premiers
  démarrages (3) identiques ; `make compare` 0 écart (dont `compare_mail.py` 1 779 cas,
  `mark_set_aside` 1 500) ; `compare-markdown` 200 000 documents, `compare-gnss` 45 380 cas,
  `compare-full` 65 014 cas : 0 écart ; 24 cibles de fuzz × 60 s sans plantage ; `make check` et
  `make valgrind` sans erreur ni fuite.

## Relais transformateur (`mh-transform`, 28/11/2026)

`bin/gnss_transform.rs` et `transform.rs` convertis : programme `build/mh-transform` (`make`),
`src/transform_main.c` (le programme) et `src/transform.c` (les règles, partagées avec le
back-office). Le calcul est entièrement celui de `c_port`, déjà prouvé au bit près (Framer,
`rewrite_1005`, `encode_frame`, codeurs 1021/1023/1026, Helmert, zone, résidus du 1023, grille du
géoïde, année décimale) : rien n'est recodé.

| Module Rust | C | État | Preuve |
|---|---|---|---|
| `transform.rs` (`Rules`, `CoordinateTransformation`, `validate`, `Transformer`) | `src/transform.c` | **équivalent prouvé** | `tools/compare_transform.py` contre `oracle-transform` (le vrai code du hub) : 40 000 cas (graine 7) et 3 000 (graine 2026), 0 écart ; `tests/test_transform.c` (les six essais de transform.rs repris, 225 vérifications) ; `fuzz_transform` |
| `bin/gnss_transform.rs` | `src/transform_main.c` | **équivalent prouvé** | `tools/compare_transform_service.py` : 10 scénarios en service contre le binaire Rust, 0 écart |
| `streams::endpoint_for`, `streams::jitter` | `src/transform_main.c` | **fait** | scénarios `base_distante`, `fin_et_reprise` |
| `ntrip::Source` (POST « chunked ») | `mh_ntrip_source_connect`, `mh_ntrip_source_send` (`src/ntrip.c`) | **équivalent prouvé** | scénarios en service (en-têtes reçus par le faux caster comparés, refus 401/409) |

Ce que prouve l'oracle (même ligne envoyée au Rust et au C, réponses comparées à l'octet près) :
lecture des règles comme `serde_json::from_value` (le relais relit le jsonb : clés dans l'ordre
d'une BTreeMap, messages sans position, clés de `min_interval_s` relues par le lecteur de nombres
de serde_json avec leur propre position), `Rules::validate`, réécriture `to_value` ; boucle du
relais sur des morceaux reçus à des instants donnés : trames coupées entre deux morceaux, CRC
faux, octets parasites, chaque règle (filtrage, décimation au milliseconde près autour de
l'intervalle, réécriture des 1005/1006 et de leurs charges trop courtes ou trop longues), messages
1021/1026/1023 sans grille, avec une grille couvrant la base ou non, grille illisible, repères
ITRF2020/ETRF2000/inconnus, toutes les options d'essai (DF151 forcé, signe du géoïde, convention
des rotations, étendue de la grille, numéro du jeu). **Trames SSR (1057–1068, 1240–1270), IGS 4076
et propriétaires (4001–4095)** : rendues intactes par le Rust quand aucune règle ne les cite
(vérifié à chaque passage, 417 trames), et par le C.

Scénarios en service (`tools/compare_transform_service.py`, PostgreSQL du banc, un faux caster
NTRIP par côté sur 127.0.0.1, les deux programmes lancés au même instant ; comparés : requêtes au
caster avec leurs en-têtes, octets publiés sous la cible à l'octet près, suite de toutes les
écritures du statut de `transform_rules` relevée par un déclencheur dans chaque base de l'essai,
alertes `transform:*`) : `nominal`, `transformation` (1021/1026/1023 avec
grille, deux relais), `transformation_sans_grille`, `attente_reference`, `regles_invalides`,
`fin_et_reprise`, `source_muette`, `rechargement` (règle changée puis désactivée en cours),
`refus_caster` (mot de passe faux, point de montage inconnu, 404, 409), `base_distante`.

Écart intermittent du scénario `rechargement` relevé à la vérification (« 1| » côté Rust seulement,
une fois sur cinq passages) : dû au banc. Les statuts étaient relevés toutes les 0,2 s ; l'état
initial (statut NULL, que ni le Rust ni le C n'écrivent jamais) n'était vu que si le premier
relevé précédait la première écriture du relais, qui arrive environ 0,07 s après le lancement
pour le C et 0,10 s pour le Rust. Le banc compare désormais toutes les écritures du statut,
relevées par un déclencheur (table `banc_statuts` de la base de l'essai) : stable sur
20 passages de `rechargement` Rust contre C et 20 Rust contre Rust (0 écart), et sur les dix
scénarios dans les deux sens (0 écart).

Changements dans le code commun : les règles (`rules_init`, `rules_validate`, `rules_text` de
`routes_stats.c`) passent dans `src/transform.c`, une seule version pour le back-office et le
relais ; la projection est lue par `ge_projection_france_parse` de `c_port` (l'ancienne
`projection_ok` du back-office refusait un nom de plus de 63 caractères que le Rust accepte, par
exemple « cc » suivi de zéros) ; `serde.c` : lecteur `mh_serde_struct_value` (from_value) et texte
des réels dans « invalid type: floating point … » écrit comme le Display de Rust (avant : %.1f,
écart connu levé) ; `ntrip.c` : source NTRIP et abandon (`cancel`) ; `journal.c` : émetteur
« gnss-transform ».

### Écarts connus de mh-transform

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| Baux de stockage (`RTKC_STORAGE_*`) | pris au démarrage | pas encore | `src/storage_lease.c` est dans `main` depuis la PR #23 (mh-hubctl) ; l'appel au démarrage de mh-transform reste à ajouter, dans une PR à part |
| Entier au-delà de i64 dans le jsonb des règles | lu en u64 (« invalid value: integer … ») | lu en réel (« invalid type: floating point … ») | lecteur jansson ; jamais écrit par l'API, qui réécrit les règles par `Rules` |
| Texte JSON des règles illisible | « json : … » de serde | « valeur JSON illisible » | impossible depuis un jsonb |
| Relais arrêté (règle changée) | abandon immédiat de la tâche | arrêt du fil dans les 200 ms | attentes découpées en tranches de 200 ms |
| Erreur de base dans `endpoint_for` | « erreur interne » | idem | non reproduit au banc |

## Outil d'exploitation hubctl (`mh-hubctl`, 28/11/2026)

`bin/hubctl.rs` (et ce qu'il appelle : `securite::reset_password_local`, `storage_lease.rs`,
`failover_control.rs`, `local_control.rs`, `redundancy::configured_status`) converti dans
`src/hubctl.c`, programme `build/mh-hubctl` (`make`, durci comme les autres). Toutes les commandes
du Rust, dans le même ordre : baux de stockage, commandes de bascule (sans base), configuration,
base (2 connexions, 30 tentatives), puis `migrate`, `user add`, `user passwd`, `user totp-off`,
`reset-password` (saisie sans écho sur le terminal, ou mot de passe tiré), `caster-sync`, `purge`,
`check`, `failover-status`, `failover status|promote|rejoin`, usage (code 2). Sorties identiques :
stdout, stderr (« Error: » et l'erreur comme anyhow l'écrit en `{:?}`, cause comprise pour les
erreurs de la base : « error returned from database: … at line N » puis « Caused by: »), code de
sortie. Rien sur le journal (le Rust n'installe pas de tracing dans hubctl).

| Module Rust | C | État | Preuve |
|---|---|---|---|
| `bin/hubctl.rs` | `src/hubctl.c` | **équivalent prouvé** | scénarios `hubctl_comptes`, `hubctl_reinit`, `hubctl_bascule`, `hubctl_baux`, `hubctl_caster`, `hubctl_caster_absent` (étape `commande` du banc) |
| `securite::reset_password_local` | `src/hubctl.c`, `mh_securite_alerte_cfg` (`src/comptes.c`) | **équivalent prouvé** : 10 caractères (comptés en caractères), compte humain seulement, réactivé, sessions révoquées, liens de courriel annulés, alerte `securite:reinitialisation-locale:<id>:<seconde>` et courriel aux administrateurs | `hubctl_comptes` (courriels comparés), `hubctl_reinit` |
| `storage_lease.rs` | `src/storage_lease.c` | **équivalent prouvé** (verrous `flock` partagés, porte d'entrée, baux transmis aux enfants) | les quatre essais Rust repris dans `tests/test_hubctl.c` ; `hubctl_baux` (19 refus et prises comparés) ; `fuzz_hubctl` |
| `failover_control.rs`, `local_control.rs` (messages) | `mh_local_request_text` (`src/local_ctl.c`) | **équivalent prouvé** : chaque refus avec le message du Rust | `hubctl_bascule` (32 commandes), `tests/test_hubctl.c` |
| `redundancy::configured_status` en `to_string_pretty` | `mh_json_text_pretty` (`src/json.c`) | **équivalent prouvé** (ordre des champs de `Status` gardé) | `hubctl_bascule`, `tests/test_hubctl.c`, `fuzz_hubctl` |

Banc : étape `commande` (`banc.py`) : la même ligne lancée avec le hubctl Rust (à côté de
`--rust`) dans l'environnement du hub Rust, et avec `build/mh-hubctl-san` dans celui du hub C
(même base que son hub, même dossier du caster, mêmes faux contrôleurs, même faux SMTP) ; code,
stdout et stderr comparés, ainsi que les demandes reçues par les faux contrôleurs ; `terminal` :
lignes tapées dans un vrai pseudo-terminal ; puis les bases comparées comme pour une route.

Changements dans le code commun : `mh_local_request` garde son comportement (l'erreur est
désormais nommée ; la réponse est lue comme `serde_json::from_slice`, sans le chemin de
serde_path_to_error, `mh_serde_value_plain`) ; `mh_caster_sync_forced` (rechargement comme dans un
processus Rust neuf, `.reload-pending` retiré seulement après un rechargement réussi) ;
`mh_securite_alerte_cfg` (sans requête) ; `mh_log_off`.

Écart du code commun relevé par le banc et corrigé : `src/config.c` écrivait ses propres messages
pour un réglage numérique illisible (« RETENTION_DAYS : nombre entier attendu ») ; le Rust
(`var_or(…).parse()?`) écrit le texte de `ParseIntError` ou `ParseFloatError` (« invalid digit
found in string », « number too large to fit in target type », « number too small to fit in
target type », « cannot parse integer from empty string », « invalid float literal »). Le C écrit
désormais le même texte, pour mh-backoffice comme pour mh-hubctl, et refuse comme le Rust un
double signe (« -+5 », que le C acceptait). Cas comparés dans `hubctl_caster`.

### Écarts connus de mh-hubctl

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| `caster-sync`, caster injoignable | « Error: error sending request » puis la chaîne des causes de reqwest (« client error (Connect) », « tcp connect error », « Connection refused (os error 111) ») | la première ligne seule (identique) | le client HTTP du C (evhttp) ne donne pas la cause ; code, fichiers du caster et base identiques ; comparé sur la première ligne (`hubctl_caster_absent`, justifié dans le scénario) |
| `check`, réponse `/net` illisible | « caster : ERREUR » et le message de serde_json | « caster : ERREUR invalid caster /net response » | message du lecteur de `/net` existant (`mh_cnet_parse`) ; non comparé |
| Argument qui n'est pas de l'UTF-8 | panique de `std::env::args()` (code 101, message avec fichier et ligne de la bibliothèque Rust) | code 101, « thread 'main' panicked: argument is not valid Unicode » | le texte de la panique dépend de la version de Rust ; non comparé (le banc passe ses arguments en UTF-8) |
| Réponse du contrôleur de bascule avec un entier au-delà de i64 | lu en u64 et réécrit | refusé (lecteur jansson) : message de serde_json | comme les autres contrôleurs locaux (écart déjà connu du lot C) ; les contrôleurs bornent à 2⁵³ − 1 |
| Base perdue au milieu d'une commande | « error communicating with database: … » de sqlx | même début, texte de libpq | non reproduit au banc |

## Agent serveur (`mh-host`, 28/11/2026)

`bin/hub_host.rs` (et ce qu'il appelle : `crates/storage_inventory.rs`, `storage_lease.rs`) :
programme `build/mh-host` (`make`), `src/host_main.c` (boucle, client HTTP vers le back-office),
`src/host_agent.c` (relevés), `src/storage_inventory.c` (inventaire du stockage), `src/hostfs.c`
(chemins, nombres et textes au comportement de la bibliothèque standard de Rust).

| Rust | C | État | Preuve |
|---|---|---|---|
| `bin/hub_host.rs` | `src/host_main.c`, `src/host_agent.c` | **équivalent prouvé** | `tools/compare_host.py` (`make compare-host`) : 48 scénarios en service contre le binaire Rust, 686 comparaisons, 0 écart (binaire assaini ; 41 scénarios et 620 comparaisons aussi avec le binaire `-O2`, avant l’ajout des 7 scénarios de jeton). Jeton `HOST_AGENT_TOKEN` qui n’est pas une valeur d’en-tête valable (CR, LF, contrôle, DEL) : rien n’est envoyé, « back-office injoignable : builder error » à chaque tour, comme reqwest (relecture de la PR #33) |
| `storage_inventory.rs` | `src/storage_inventory.c` | **équivalent prouvé** | mêmes scénarios (disques, volumes, emplacements, SMART de l'hôte, racine native) ; `tests/test_host.c` |

- **Rien n'est fait sur l'hôte.** L'agent lit /proc, /sys et la socket Docker ; une demande
  d'action (mise à jour système, nettoyage Docker, redémarrage) rendue par le back-office est
  seulement écrite dans `HOST_STATE_DIR/request`, que le service systemd de l'hôte exécute
  (deploy/host/, non porté, hors du hub). Le seul programme lancé est `smartctl -j -H -n standby`
  (lecture seule) quand la racine de l'hôte est « / », comme le Rust.
- **Comparaison** : chaque agent tourne pour de vrai avec ses faux fichiers de l'hôte (arbres posés
  à l'identique), sa fausse socket Docker et son faux back-office sur 127.0.0.1. Comparés, relevé
  par relevé : le JSON envoyé (ordre des clés de serde, réels de ryu, débits réseau seulement
  présents ou non, places libres à 64 Mio près), les en-têtes, chaque requête à Docker (octets
  compris) et leur ordre, le fichier `request`, le journal, les erreurs de démarrage (texte et
  code). Scénarios : nominal (sept relevés : demandes `update` et `reboot` écrites, réponses 500,
  404, 599, corps illisible), demande impossible à écrire, hôte vide, contenus bizarres de /proc et
  /sys (compteurs au maximum, NaN, inf, clés en double, blancs Unicode, texte non UTF-8), 13 listes
  de processeurs en ligne, réponses Docker abîmées (chunked, sans en-tête, JSON coupé, noms en
  double), 9 variantes de `data_mount`, 6 rapports SMART de l'hôte (frais, vieux, droits, lien,
  schéma réel, taille en réel), racine native, back-office injoignable, URL refusée, HTTPS non
  reconnu, « / » final, jeton absent, baux incomplets, intervalle illisible. Le binaire `-O2` passé
  sous valgrind dans les mêmes scénarios : aucune erreur mémoire (seuls des écarts de minutage,
  valgrind étant lent).
- `tests/test_host.c` : les trois essais de hub_host.rs et les six de storage_inventory.rs repris,
  plus `dechunk`, les chemins, la canonicalisation et `smartctl` avec de faux programmes (sortie,
  codes, délai, sortie trop longue, signal, programme absent) : 109 vérifications, ASan/UBSan et
  valgrind. `fuzz_host` : 724 481 essais en 120 s, aucun défaut.
- Défauts du premier jet trouvés par la comparaison et les essais : longueur d'un fichier lue avant
  sa lecture (ordre d'évaluation des arguments en C), sortie de `smartctl` de plus de 64 Kio non
  repérée (plafond du tampon), journal écrit sur stderr au lieu de la sortie standard (tracing).
- `realpath` (extension XSI) n'est pas employé : `canonicalize` est écrit avec `lstat` et
  `readlink`.

### Écarts connus de mh-host

| Point | Rust | C | Remarque |
|---|---|---|---|
| Corps « chunked » de Docker coupé au milieu d'un caractère UTF-8 | `&after[..n]` **panique** | octets gardés | défaut du Rust, jamais vu avec le vrai Docker (corps ASCII) |
| Entier de plus de 2^63 dans un relevé | u64 exact | réel (jansson n'a pas d'entier au-delà de i64) | compteurs de /proc et de Docker loin de cette borne |
| Back-office en HTTPS | rustls et les racines de webpki | OpenSSL et les autorités du système, nom vérifié | le hub sert l'agent en HTTP local (`http://127.0.0.1:80`) ; refus d'un certificat inconnu comparé |
| URL du back-office dans le message d'erreur | sérialisation du crate url | schéma et hôte en minuscules, port par défaut retiré, chemin tel quel | identiques sans « . » ni « .. » ni caractère à coder dans le chemin |
| `smartctl` absent sous valgrind | — | vérifié par `access` avant `posix_spawn` (qui ne signale pas toujours un échec d'exec) | même résultat (« unavailable ») |

## Contrôle qualité temps réel (`gnss_qc`), en plusieurs lots (28/11/2026)

`bin/gnss_qc.rs` (1 044 lignes) s'appuie sur `qc.rs`, `sky.rs`, `ephstream.rs`, `archive.rs`
(écriture), `service_probe.rs` et `vbs.rs` : plus de 4 500 lignes de Rust. Une PR par fonction
(AGENTS.md § 3), branches empilées :

| Lot | Contenu | État | Preuve |
|---|---|---|---|
| A | `qc.rs` : `Analyzer` (fenêtres de 10 s, MSM, latence, 1005/1006, 1033, 1230, éphémérides, score sur 100), `compare_bench` | **équivalent prouvé** : `src/qc.c` | `tools/compare_qc.py` contre `oracle-qc` (le vrai code du hub) : 30 000 cas (graine 11, 108 188 fenêtres, 3 021 bancs) et 2 000 (graine 2026), 0 écart, chaque fenêtre comparée en entier telle que serde l'écrit ; `tests/test_qc.c` (les deux essais de qc.rs) ; `fuzz_qc` |
| B | `sky.rs` : `SkyAnalyzer` (skyplot, C/N0, suite des messages, grille des époques, qualité par signal), éphémérides partagées (`SharedNav`), `DuplicateWatch` (doublons entre points de montage) | **équivalent prouvé** : `src/sky.c` | `tools/compare_qc.py` contre `oracle-qc` (commandes `ciel` et `doublons`) : 500 cas « ciel » (graine 2026, 2 204 fenêtres, 7 773 satellites avec élévation) et 300 (graine 11, 1 312 fenêtres), 10 000 et 5 000 suites « doublons » (724 et 314 verdicts « duplicate »), 0 écart, chaque fenêtre comparée en entier (json!(sats), to_value(&suite)) ; 386 et 244 cas « ciel » ont au moins un motif à égalité choisi autrement, 46 et 26 suites « doublons » une égalité, tous vérifiés comme ci-dessous ; `tests/test_sky.c` (les neuf essais de sky.rs, 97 vérifications) ; `fuzz_sky`. Écart toléré, compté à part et vérifié : voir ci-dessous |
| C | `ephstream.rs` (`EphStore` : flux d'éphémérides du réseau) et écriture de l'archive RTCM (`archive::Archiver`, `purge`, `compress_closed`) | **équivalent prouvé** : `src/ephstream.c`, `src/archive_w.c` | `tools/compare_qc.py` contre `oracle-qc` (commandes `eph`, `arch`, `purge`, `compresse`) : 20 000 + 5 000 flux d'éphémérides (204 164 trames publiées) et 2 000 + 2 000 arbres d'archive (graines 2026 et 11), 0 écart ; réponses, avertissements (texte exact de `tracing::warn!`) et arbre de fichiers après coup comparés (contenu des `.gz` octet pour octet) ; `tests/test_archive.c` (les trois essais Rust) ; `fuzz_archive` |
| D | rovers de contrôle (`service_probe.rs` : réglages, chemin public ou interne, GGA, `Collector`, `measure`, `classify`, hystérésis, alertes) et part pure des sondes VBS de `gnss_qc` (`vbs::nearest_known_base`, ce que sert le point de montage VBS, détail et événement) ; client NTRIP : GGA et TLS | **équivalent prouvé** : `src/service_probe.c`, `src/ntrip.c` | `tools/compare_qc.py` contre `oracle-qc` (commandes `reglages`, `chemin`, `gga`, `collecte`, `classe`, `hyst`, `alerte`, `vbs`, `mesure`) : 40 000 cas purs et 600 cycles de mesure contre un faux caster local (graines 2026 et 7), 0 écart ; `tests/test_service_probe.c` (les essais de service_probe.rs, six cycles contre un faux caster libevent compris) ; `fuzz_probe` |
| E | le programme `mh-qc` (`bin/gnss_qc.rs` : suivis des bases, ciel et doublons, flux d'éphémérides, archive, bancs, sondes VBS, rovers de contrôle, écritures en base, alertes) | **équivalent prouvé** : `src/qc_main.c`, programme `build/mh-qc` | `tools/compare_qc_service.py` : 8 scénarios en service contre le binaire Rust `gnss-qc` (deux faux casters locaux, deux copies de la base du banc), dernier passage complet : 8 scénarios, 0 écart (requêtes, écritures en base, alertes, flux publié, archive) ; sous ASan/UBSan (`build/mh-qc-san`), aucun rapport |

Lot B, écarts tolérés (deux seulement, tous deux dus à l'ordre d'un `HashMap` du Rust, qui change
d'un lancement à l'autre ; le Rust contre lui-même diffère de la même façon) :

- **motif de salves à égalité** (`suite.pattern`) : quand plusieurs motifs sont également
  fréquents, le Rust prend le premier rencontré dans son `HashMap`, le C le plus petit dans l'ordre
  des octets. Le banc rejoue les morceaux du cas, reconstruit lui-même les salves et n'accepte la
  différence que si les deux motifs sont parmi ceux à égalité ; tout le reste de la fenêtre doit
  être identique.
- **doublon à égalité** (`DuplicateWatch::observe`) : quand deux autres flux sont également
  identiques, le Rust garde le premier rencontré dans son `HashMap`, le C le premier enregistré ;
  le nom retenu peut changer la série en cours (et donc un verdict suivant). Le banc a un modèle
  de `observe` qui explore tous les choix possibles à égalité : les verdicts du Rust et du C
  doivent être chacun une suite possible, et identiques entre eux quand aucune égalité ne se
  présente.

Deux défauts du premier jet trouvés par la comparaison et corrigés : un motif de salve plus long
que 127 caractères était tronqué (deux salves longues confondues), et `qsort` recevait un pointeur
nul sur une fenêtre sans satellite (UBSan). Les noms de points de montage et de bancs de
`DuplicateWatch` ne sont plus bornés (le Rust prend des `String`) ; le banc essaie des noms de plus
de 300 caractères de même préfixe.

Où le hub aurait besoin d'un nouveau type de point de montage « opaque / SSR-X » : `SkyAnalyzer`
lit tout flux comme du RTCM (`Framer`) ; un flux SSR-X (préambule `SX`, pas de 0xD3) n'y donnerait
aucune trame, donc une fenêtre vide, sans erreur. Le lot E (programme `mh-qc`) devra écarter ces
points de montage de l'analyse du ciel et des doublons, comme le Rust devra le faire, d'après leur
type ; rien n'est fait dans ce lot.

Lot C, notes :

- Chaque arbre d'archive est construit deux fois à l'identique, le Rust et le C travaillent
  chacun dans son dossier (chemins relatifs, donc avertissements identiques au caractère près).
  Les arbres essayés contiennent des noms de jour bizarres (lus comme `parse_date` de horodate :
  espaces Unicode, année signée qui prend tous les chiffres, 29 février, bornes ±262 143), des
  noms d'heure bizarres (`+5`, `005`, `24`, chiffres pleine largeur), des `.gz` déjà là (reprise),
  des `.gz.tmp` périmés, des dossiers et des liens cassés à la place des heures, des liens vers
  l'extérieur dans un jour purgé (non suivis), des jours qui sont des fichiers ou des liens.
- **Le Rust s'arrête en erreur** (`panic`) dans deux cas extrêmes : `HUB_ARCHIVE_DAYS` qui fait
  sortir la date limite des bornes de horodate (plus de 96 millions de jours), et une heure 23 du
  jour `+262142 1231`. Le C rend `MH_ARCH_PANIC` au même endroit (ce qui a déjà été compressé
  l'est) ; dans gnss_qc, la passe tourne dans `spawn_blocking(…).unwrap_or((0, (0, 0)))`, le
  lot E fera de même.
- Les avertissements sont rendus par une fonction de rappel (texte exact) ; le lot E les enverra
  au journal.
- Arithmétique des instants d'`EphStore` enveloppante, comme le Rust compilé en release (les
  cas en essaient près de `i64::MAX`).
- SSR-X : l'archive écrit les octets tels que reçus (un flux SSR-X s'y archiverait sans changement)
  ; `EphStore` ne voit que des trames RTCM (rien dans un flux SSR-X). Rien à faire dans ce lot ;
  le lot E décidera, d'après le type du point de montage, s'il archive un flux SSR-X.

Lot D, notes :

- **Client NTRIP (`src/ntrip.c`)** : `Client::connect` avec GGA (contrôlée après les autres champs,
  en-tête `Ntrip-GGA`, puis renvoyée comme phrase), `send_gga`, et **TLS** sur le chemin public :
  OpenSSL sur des BIO mémoire (le réseau reste à libevent). Chaque en-tête d'enregistrement reçu
  passe d'abord par le contrôle du deframer de rustls (type, version 0x03XX, longueur), et les
  erreurs sont écrites comme rustls : `received corrupt message of type InvalidContentType`,
  `UnknownProtocolVersion`, `InvalidEmptyPayload`, `MessageTooLarge`, `received unexpected
  message: got ApplicationData when expecting Handshake`, `received fatal alert: HandshakeFailure`
  (noms des 35 alertes), `tls handshake eof`, fin sans close_notify, nom de caster refusé (règles
  de rustls-pki-types). Certificat, dans l'ordre de webpki : version v3 (sinon
  `UnsupportedCertVersion`), dates (`certificate expired` / `not valid yet`, avec les secondes),
  autorité employée comme certificat final (`CaUsedAsEndEntity`), chaîne (`UnknownIssuer`), nom
  (`certificate not valid for name …`). Tous comparés au Rust sur 127.0.0.1, sauf le dernier.
- **Écarts connus (TLS)** : le Rust ne fait confiance qu'aux autorités de webpki-roots, le C à
  celles du système (mêmes autorités publiques en pratique) ; une erreur de chaîne autre que
  celles ci-dessus (EKU, signature, contrainte de nom…) est écrite avec le texte d'OpenSSL ; le
  message « nom de certificat » n'est pas comparable localement (il faudrait un certificat
  reconnu par webpki-roots). Une connexion TLS réussie n'est donc vérifiée qu'en C (autorité
  d'essai ajoutée : même mesure, octet pour octet, que le Rust sur le même flux en clair).
- **Mesure** : les cycles comparent tout ce qui ne dépend pas des horloges (trames, octets, CRC,
  époques, satellites, 1005, position, texte d'erreur), la présence des durées et de la latence,
  et la requête reçue par le faux caster (en-têtes, agent interne, GGA) octet pour octet.
  Scénarios : ICY, HTTP « chunked », 401, sourcetable, réponse illisible, fermeture, caster muet,
  connexion refusée, flux coupé, et les cas TLS ci-dessus.
- **Sondes VBS** : la décision « base physique à moins de 50 m, sinon position synthétique » est
  écrite dans `bin/gnss_qc.rs` (pas dans la bibliothèque) ; l'oracle en recopie les lignes. Le
  programme Rust lui-même sera comparé en service au lot E.
- `qc.c` : `mh_qc_push_frames` rend chaque trame (le `Vec<Frame>` de `Analyzer::push`).
- SSR-X : un rover de contrôle sur un point de montage SSR-X ne verrait aucune trame RTCM
  (« en panne : aucune trame RTCM valide ») ; le lot E devra ne pas en créer sur ces points de
  montage, d'après leur type. Rien à faire ici.

## Frontal public (`frontal.rs`, 29/11/2026)

`frontal.rs` (295 lignes) : la tâche de fond du back-office qui lit, toutes les 15 minutes la
première heure puis toutes les 6 heures, le certificat servi par le frontal public pour chaque nom
public (`PUBLIC_API_NAME`, `PUBLIC_NTRIP_NAME`) à l'adresse `HUB_FRONTAL_CHECK`, sans le vérifier,
et lève `frontal:cert:<nom>` (échéance à moins de 21 jours : avertissement ; à moins de 7 jours ou
dépassée : critique ; certificat provisoire autosigné encore servi après une heure : avertissement)
ou `frontal:down` (aucun nom lu). Ce n'est pas une route : l'inventaire des routes ne la voyait
pas, l'inventaire du 28/11 l'a trouvée.

| Module Rust | C | État | Preuve |
|---|---|---|---|
| `frontal::spawn`, `check_once` | `src/frontal_fond.c` : un fil de mh-backoffice (lancé avant le serveur, arrêté avec lui : attentes et lectures coupées en moins d'une seconde), alertes par `mh_alert_raise_data` / `mh_alert_resolve` | **équivalent prouvé** | `tools/compare_frontal_service.py` (`make compare-frontal-service`) : voir ci-dessous |
| `frontal::peer_cert` | `src/frontal.c` : adresse lue comme `ToSocketAddrs` (adresse, sinon `getaddrinfo` ; « invalid socket address », « invalid port value », « failed to lookup address information: … »), connexion en 10 s (« connection timed out », erreurs de l'OS « … (os error N) »), nom comme `ServerName` de rustls (« invalid dns name » ; SNI pour un nom seulement, point final retiré), OpenSSL réglé comme le fournisseur ring de rustls (TLS 1.2 et 1.3, mêmes suites, groupes et signatures, aucune vérification), chaque lecture et écriture en 10 s, deframer de rustls avant OpenSSL (types, versions, longueurs, alertes en clair, premier enregistrement ; alertes d'avertissement ignorées), fin de flux (« unexpected end of file »), alertes chiffrées de TLS 1.3 nommées comme rustls | **équivalent prouvé** | `tools/compare_frontal.py` (`make compare-frontal`) |
| `frontal::verdict`, `targets` | `src/frontal.c` | **équivalent prouvé** | idem |
| x509-parser (`issuer().to_string()`, `subject()`, `not_after`) | `mh_frontal_name_string` (DER du nom lu comme x509-parser 0.18.1 : abréviations, registre d'oid-registry 0.8.1 dans `src/frontal_oids.h` produit par `tools/oid_tables.py`, « OID(…) », valeurs en hexadécimal, UTF-8 et UTF-16 stricts, « <X509Error: Invalid X.509 name> ») | **équivalent prouvé** sur les certificats que les deux lecteurs acceptent | idem (commande `x509`) |

Preuves (PostgreSQL 16 : `PG_BIN=/usr/lib/postgresql/16/bin`, banc dans son propre dossier
`BANC_DIR`) :

- **En service** (`tools/compare_frontal_service.py`) : 15 scénarios côte à côte (hub C avec son mh-poller, comme en production ; 67 minutes, cinq passages chacun) : valide, seuils de 21 et 7 jours avec relèvement, critique puis avertissement (pas d'abaissement), expiré puis renouvelé, provisoire dans l'heure de grâce puis après, provisoire proche de l'échéance, injoignable puis revenu, mauvais protocole (HTTP, remise à zéro, TLS 1.0 seul, silence de 10 s), certificat d'un autre nom, nom refusé par rustls, un seul nom, adresse invalide, pas de frontal, noms vides, blancs Unicode. **0 écart** : 33 écritures de la surveillance dans `alerts` (dans l'ordre), l'état des envois de chaque alerte à la fin, 23 rapports `error_reports`, 79 lignes du journal, 92 connexions TLS (SNI) identiques ; arrêt propre du hub C, aucun rapport ASan/UBSan. Banc rendu déterministe le 29/11 (deux écarts vus par le coordinateur sur une machine chargée, dus au banc) : les mises à jour de la seule tâche d'envoi des alertes (`*_notified_at`, toutes les 10 s, sans lien avec les passages) ne sont plus rangées parmi les écritures de la surveillance (leur rang variait : une UPDATE d'envoi entre les deux INSERT d'un passage ou après), l'état des envois étant comparé à la fin ; le port « fermé » du faux frontal est fermé par shutdown puis close (un close seul, pendant qu'un fil attend dans accept, laissait l'écoute vivante jusqu'à la connexion suivante : sous charge, la connexion du second nom arrivait avant que ce fil ne reprenne la main et était remise à zéro au lieu d'être refusée) ; la fin du banc se compte depuis le dernier hub lancé. Repassé deux fois après correction, dont une sous charge soutenue (charge moyenne 7 sur 4 cœurs) : 0 écart.
- **Commande par commande** (`tools/compare_frontal.py`, oracle `oracle-frontal` qui compile le
  vrai `frontal.rs` par `#[path]`, alertes et `PgPool` en bouchons) : **11 567 comparaisons, 0 écart** (lecture du certificat sur 68 certificats aux seuils, noms de toutes formes, 7 clés × 4 versions de TLS, SNI, 23 noms, 18 adresses, 30 réponses brutes, délais de lecture et de connexion ; 4 000 verdicts ; 400 jeux de variables ; passages entiers avec alertes et journal ; certificats lus directement : 2 000 noms tirés au hasard et 6 000 abîmés, dont 2 172 refusés par OpenSSL seulement et 164 par x509-parser seulement, comptés à part).
- `tests/test_frontal.c` : les deux essais de `frontal.rs` repris (`echeances`,
  `lecture_du_certificat_servi` avec un serveur TLS OpenSSL local), deframer, noms, adresses,
  variables, arrêt pendant une lecture : 51 vérifications, sous ASan/UBSan (`make check`) et
  valgrind ; `fuzz_frontal` (octets reçus du frontal, par morceaux et d'un bloc : même verdict
  exigé ; certificat et nom DER ; adresse) : 14 505 715 essais en 300 s, aucun plantage.

### Écarts connus de la surveillance du frontal

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| Certificat que le lecteur d'OpenSSL refuse (VisibleString dans un nom, UTF-8 ou UTF-16 invalide, encodage DER abîmé) | lu par x509-parser (ou refusé, selon le cas) | négociation refusée par OpenSSL, texte d'OpenSSL | le client TLS d'OpenSSL lit le certificat ; aucun certificat de Let's Encrypt ni du frontal n'est concerné ; compté à part par `compare_frontal.py` |
| Certificat abîmé que x509-parser refuse et qu'OpenSSL lit | « certificat illisible : … » (texte de x509-parser) | lu | idem, compté à part |
| Message de poignée de main mal formé (ServerHello tronqué…) | texte de rustls (« received corrupt message of type MissingData(…) ») | texte d'OpenSSL | seuls les refus du deframer, les alertes et les erreurs de socket sont écrits comme rustls ; montré à part par `compare_frontal.py` |
| Autres refus de la négociation par OpenSSL (clé trop courte, signature fausse…) | texte de rustls | texte d'OpenSSL | idem |

Défaut du C trouvé par la comparaison en service et corrigé : les avertissements de
`src/frontal_fond.c` partaient au journal en base sous le code `rtkc_hub::frontal_fond`
(nom du fichier) au lieu de `rtkc_hub::frontal` (table de `src/journal.c` complétée).

Relevé au passage (non corrigé ici, hors du lot) : le deframer de `src/ntrip.c` (client NTRIP en
TLS, lot D du contrôle qualité) attend cinq octets avant de juger un en-tête, compte Heartbeat parmi
les types connus et écrit une alerte inconnue « Unknown(n) » ; rustls juge le type dès le premier
octet, ne connaît pas Heartbeat et écrit « AlertDescription(0xnn) ». Seuls les messages d'erreur
d'un caster qui ne parle pas TLS en seraient changés.

## AC du hub et certificat 8443 (`tls.rs`, 28/11/2026)

`crates/hub/src/tls.rs` (HTTPS de l'API des stations, document 13) et son emploi par
`bin/backoffice.rs` : `src/tls.c` (`mh_tls_ensure`, `mh_tls_public`), `src/pem.c` (pem 4.0.0 et
base64 0.23.1, messages compris), `src/server.c` (démarrage et renouvellement).

- **Même dossier, mêmes fichiers** : `ca-bundle.json` (0600), `server-bundle.json` (0600, méta
  aplatie), `ca.pem` (0644), dossier en 0755 ; écriture atomique (`*.tmp` synchronisé, renommage,
  dossier synchronisé) ; JSON écrit comme serde_json (ordre des champs, échappements). Un dossier
  créé par le C est repris par le Rust sans réémission, et l'inverse.
- **Mêmes états** : lot lu (version, `check_ca` : clé, PEM, X.509, AC, clé concordante,
  auto-signature), ancienne disposition (`ca.pem` + `ca.key`, reprise vérifiée puis retrait de
  `ca.key`, `server.pem`, `server.key`, `server.json`), dossier neuf seulement, sinon refus
  « état partiel (…) » ; mêmes messages au caractère près (« HTTPS des stations refusé : … »,
  erreurs de serde_json, de pem, de rcgen, de std::io avec « (os error N) »).
- **Mêmes certificats** que rcgen 0.14.10 : clés ECDSA P-256 au format PKCS#8 de ring, numéro de
  série tiré du SHA-256 de la clé publique, extensions dans l'ordre et avec la criticité de rcgen
  (AKI, SAN, KU, EKU, SKI, BasicConstraints), UTCTime (GeneralizedTime à partir de 2050),
  émetteur réécrit comme `Issuer::from_ca_cert_pem` (un attribut par RDN, types de chaîne gardés,
  attributs de même type fusionnés), AKI = SKI de l'AC (sinon SHA-256 de sa clé). AC P-384,
  Ed25519 et RSA (2 048 à 4 096 bits) reprises et signataires comme dans le Rust.
- **Clés lues comme ring** (`KeyPair::from_pem`) : PKCS#8 seulement (repérage de
  rustls-pki-types), Ed25519 v1/v2, P-256/P-384 (scalaire dans l'intervalle, clé publique
  présente et concordante, paramètres facultatifs), RSA avec les contrôles de
  `RsaKeyPair::from_components_` (facteurs de taille égale multiple de 512 bits, n | p·q, d, qInv,
  dP, dQ) ; le reste refusé (« Could not parse key pair »).
- **Adresses** : analyseur d'adresses IP de Rust recopié (`IpAddr::from_str`), pas `inet_pton`
  (qui refuse « ::1:2:3:4:5:6:7 », accepté par Rust).
- **Démarrage** (backoffice.rs) : `ensure` avant l'écoute en clair ; refus journalisé en erreur
  (`{e:#}`) et HTTPS non démarré, le reste du hub oui ; « HTTPS des stations sur … (adresses),
  empreinte SHA-256 de l'AC … ». Renouvellement toutes les 6 h (première fois 6 h après le
  démarrage) : certificat réémis → contexte TLS remplacé (les connexions ouvertes gardent
  l'ancien), « certificat serveur renouvelé et rechargé » ; erreurs en avertissement
  (« renouvellement du certificat : … », « rechargement du certificat : … »). L'ancienne lecture de
  `server.pem`/`server.key` du C est retirée (le Rust ne les lit pas ; `ensure` les retire).
- `GET /api/v1/station-ca` lit maintenant la méta par `mh_tls_public` (lecture de
  `ServerBundle` comme serde : champ en double, `-0`, réels refusés), au lieu d'une lecture
  approchée.

Preuves :

- `make compare-tls` (`tools/compare_tls.py` contre `oracle-tls`, qui compile le vrai `tls.rs`
  par `#[path]` avec rcgen, pem, ring, x509-parser et serde_json aux versions du Cargo.lock
  racine) : 1 324 comparaisons de scénarios (dossier neuf, relance, autres adresses, adresse
  refusée, reprise croisée, état partiel, 34 variantes de `ca-bundle.json`, 20 de
  `server-bundle.json`, autre AC, clé échangée, ancien profil, ancienne disposition reprise ou
  refusée, erreurs de fichiers, AC openssl P-256, P-384, Ed25519, RSA 2 048, refusées (RSA 1 024,
  P-521, sans BasicConstraints, CA:FALSE, auto-signature fausse), noms distinctifs à plusieurs
  attributs, échéances à 29, 31 et 400 jours, 44 adresses, `public_info`), 679 clés (rcgen,
  openssl, cryptography, PKCS#1, SEC1, altérées) et 20 000 PEM tirés au hasard (graine 2026),
  puis 100 000 (graine 11) : 0 écart. Comparé : succès ou message (dossier remplacé par {DIR}),
  `renewed`, journal, empreinte, fichiers et modes, ordre des champs des lots, forme des
  certificats émis et leurs invariants (série et SKI tirés de la clé, AKI, signature, 90 j + 1 h).
- `tests/test_tls.c` : les quatre essais de tls.rs repris, plus PEM et base64, fichiers,
  `public_info`, et une poignée de main TLS en mémoire (client en X.509 strict, adresse vérifiée,
  adresse absente refusée, nouveau certificat servi après réémission) : 90 vérifications, sous
  ASan/UBSan et valgrind ; `fuzz_tls` (PEM, base64, clés, lots JSON et adresses sur un vrai
  dossier) : 55 107 essais en 120 s.
- Banc (PostgreSQL 16) : les scénarios `"tls": true` (`appairage`, `moteur_ssr`,
  `stations_enrolement`) passent par `mh_tls_ensure` côté C (AC d'essai openssl reprise sans
  réémission) : 196 requêtes identiques, bases identiques.
- Deux défauts du premier jet trouvés par la comparaison : bourrage « = » absent du base64 des PEM
  écrits, clés RSA acceptées par ring refusées (contrôles d'OpenSSL au lieu de ceux de ring).
  Toutes les valeurs de retour d'OpenSSL du nouveau code sont vérifiées (contexte TLS compris).

Écarts connus :

| Point | Rust | C | Remarque |
|---|---|---|---|
| Certificat de l'AC illisible (DER mal formé) | message de x509-parser (« Parsing Error: … ») | « certificat X.509 mal formé » | préfixe identique (« HTTPS des stations refusé : certificat de l'AC illisible : ») ; le détail dépend de l'analyseur, comparé jusqu'au préfixe |
| Acceptation d'un certificat X.509 limite | x509-parser | OpenSSL (`d2i_X509`) puis lecture DER du C | certificats bien formés (rcgen, openssl, cryptography) lus de même ; cas limites non comparés |
| Chaînes BMP, T61, Universal du nom de l'AC | validées par rcgen (`InvalidAsn1String`…) | recopiées telles quelles | aucune AC du hub ni du banc n'en a |
| Clé RSA : acceptation par ring | `RsaKeyPair::from_pkcs8` | mêmes contrôles écrits avec OpenSSL (BIGNUM) | 0 écart sur le corpus (clés saines et altérées) ; l'ordre des contrôles n'importe pas (même message) |
| Adresse d'écoute dans le journal de démarrage | `SocketAddr` relue (`tls_bind.parse()`, arrêt du back-office si illisible) | texte de HUB_TLS_BIND tel quel ; adresse illisible : écoute refusée, journalisée | identiques pour une adresse écrite normalement (banc : « 127.0.0.1:PORT ») |
| Renouvellement de 6 h | tokio | minuterie libevent dans le fil réseau | non rejoué au banc (6 h) ; `ensure` et la réémission sont comparés directement |
Lot E, notes :

- **Déroulement** : celui de `bin/gnss_qc.rs`, un fil par tâche tokio (suivi d'une base, sonde
  VBS, rover de contrôle ; flux d'éphémérides, bancs, archive). Minuteries de
  `tokio::time::interval` (premier tick immédiat, rattrapage en rafale). Une tâche arrêtée
  (base retirée ou modifiée, rover supprimé) s'interrompt dans les 200 ms, cycle de mesure
  compris (`mh_probe_measure_cancel`), comme `JoinHandle::abort`.
- **Comparé en service** (`tools/compare_qc_service.py`, flux simulés par `mh-gnss archive`
  envoyés aux mêmes instants des deux côtés) : `stream_qc` ligne à ligne (au dernier près à
  l'arrêt), `stream_sky`, `bases`, `base_positions`, `alerts` (clé, niveau, source, base,
  message, données, close ou non), `settings` « bench:* », `vbs_probes`, `service_probes`,
  `service_probe_results`, requêtes reçues par le caster (en-têtes, agent, GGA sans son heure),
  trames publiées sous le flux d'éphémérides, fichiers de l'archive. Scénarios : `nominal`
  (base locale, base distante, base non suivie), `reference_et_ecart` (référence fausse : alerte
  de position ; référence prise de la 1005 et suivi relancé), `muet_et_injoignable` (flux muet,
  reconnexion, base absente : alerte qc:unreachable), `bancs` (deux récepteurs d'un banc, un banc
  seul), `doublons` (deux points de montage qui portent le même flux : alerte après trois
  minutes), `sondes_et_rovers` (sonde VBS pass-through, sonde arrêtée, rover de contrôle bon et
  rover sur un point de montage absent : alerte critique), `ephemerides_et_archive` (flux EPH
  publié, archive d'une base locale), `retraits` (base archivée et rover supprimé en cours).
- **Hors comparaison** : durées mesurées à l'arrivée (latences, `last_by_type`, cadence et
  régularité des salves, intervalles, place des époques), heure de la GGA, `pg_notify`, journal
  `error_reports` (textes du hub C, comme pour les autres programmes).
- **Courses du banc évitées** : la boucle de 30 s et les fenêtres de 10 s / 60 s tombent sur les
  mêmes secondes quand une connexion s'ouvre au démarrage ; un suivi relancé à cet instant
  (référence posée par la première 1005, base archivée) écrit ou non la fenêtre en cours selon
  quelques millisecondes, chez le Rust comme chez le C. Les scénarios posent donc la référence
  des bases (sauf `reference_et_ecart`, qui vérifie la relance) et décalent la connexion d'une
  base retirée (première connexion refusée : reprise 2 s plus tard, `jitter(2 s)` vaut toujours
  2 s).
- **Points de montage SSR-X** : rien ne les distingue encore en base (pas de type de point de
  montage) ; `mh-qc` les traite exactement comme le Rust. Quand ce type existera, le contrôle se
  placera aux endroits suivants (mêmes endroits dans `bin/gnss_qc.rs`) :
  - `sync_targets` / requête `SQL_QC_TARGETS` (liste des bases suivies) : un point de montage
    SSR-X n'est pas suivi par l'Analyzer (ni fenêtres `stream_qc`, ni score santé, ni alertes
    `qc:latency`, `qc:position`, `qc:crc`, `qc:score`, `qc:unreachable` sur un flux qui n'a pas
    de trame RTCM : aujourd'hui il serait « muet » et relancé toutes les `ALERT_SILENT_AFTER_S`) ;
  - `run()` : `SkyAnalyzer` et `check_duplicate` (ciel et doublons) ; l'archive peut garder un
    flux SSR-X tel quel (octets bruts), à décider ;
  - `store()` : alertes `qc:*` ;
  - `sync_service` / `follow_service_probe` : pas de rover de contrôle sur un point de montage
    SSR-X (il serait toujours « en panne : aucune trame RTCM valide ») ;
  - le flux d'éphémérides ne voit que des trames RTCM : rien à faire.
- `mh-qc` prend les baux de stockage (`RTKC_STORAGE_*`) au démarrage, comme le Rust.

## Serveur MCP (`mh-mcp`, 29/11/2026)

`bin/mcp.rs` converti dans `src/mcp.c` (protocole, outils, appel du hub) et `src/mcp_main.c`
(programme `build/mh-mcp`, `make`, durci comme les autres), avec trois modules propres au
programme, parce que les sorties du Rust dépendent au caractère près de ses bibliothèques :
`src/mcp_json.c` (valeur et lecteur de serde_json : u64 et i64 exacts, flottants lus sans
`float_roundtrip`, profondeur 128, messages « … at line L column C », écriture compacte et
« pretty » aux clés triées), `src/mcp_url.c` (sous-ensemble WHATWG du crate url : schémas
spéciaux et non spéciaux, IPv4 abrégées, hexadécimales et octales, IPv6, segments « . » et « .. »,
résolution relative, chemins opaques, « /. » des adresses sans hôte, file sans lettre de lecteur,
requête form-urlencoded) et `src/mcp_http.c` (client HTTP/1.1 de reqwest 0.12 sur hyper 1 :
en-têtes dans l'ordre de reqwest, Basic depuis l'adresse puis Bearer, TLS ≥ 1.2 avec les racines du
système plus HUB_CA_FILE, SNI pour les noms seulement, délai global de 30 s, « chunked », 1xx,
limite d'en-têtes de hyper, redirections de tower-http et reqwest : 301/302 POST → GET, 303 → GET,
10 au plus, en-têtes de corps retirés, `swap_remove` de HeaderMap, identifiants retirés vers un
autre hôte, Referer, fragment laissé de côté, textes d'erreur de reqwest sur l'adresse d'origine).
La table des 18 outils est tirée de `mcp.rs` par `tools/mcp_tools.py` (`make mcp-tools`,
vérifiée par `make mcp-tools-check`, appelé par `make check`), sauf `propose` et `help`, corrigés
en C (table `CORRIGES` du même script, voir « Écarts voulus » plus bas) : pour ces deux-là, le
script vérifie que `mcp.rs` porte toujours exactement l'ancienne entrée et s'arrête sinon.

| Module Rust | C | État | Preuve |
|---|---|---|---|
| `bin/mcp.rs` (`handle`, `main`, `Hub::from_env`, `Hub::call`, `truncate`, `--list-tools`) | `src/mcp.c`, `src/mcp_main.c` | **équivalent prouvé**, sauf `propose` et `help` (corrigés : écart voulu, vérifié) | `tools/compare_mcp.py` (`make compare-mcp`) ; les deux essais Rust repris dans `tests/test_mcp.c` |
| serde_json `Value` (lecture, écriture, `to_string_pretty`) | `src/mcp_json.c` | **équivalent prouvé** sur les entrées du programme | `compare_mcp.py` (JSON invalide, corps du hub, 400 corps tirés au hasard) ; `fuzz_mcp` |
| url (parse, join, form_urlencoded) | `src/mcp_url.c` | **équivalent prouvé** sauf IDNA (écart connu) | 52 formes de HUB_URL, redirections ; `fuzz_mcp` (écriture relue : même écriture) |
| reqwest blocking (envoi, redirections, TLS, erreurs) | `src/mcp_http.c` | **équivalent prouvé** (requêtes reçues comparées à l'octet près) | `compare_mcp.py` : 73 réponses de hub, 25 scénarios de redirection, 10 en HTTPS (dont un HTTP vers un port TLS) |

Comparaison (`tools/compare_mcp.py`, 127.0.0.1 seulement) : mêmes lignes JSON-RPC, même
environnement, mêmes faux hubs (HTTP, et HTTPS avec une AC d'essai fabriquée à chaque passage) ;
comparés : sortie standard à l'octet près, erreur standard, code de sortie et requêtes reçues
(ligne, en-têtes dans l'ordre et à la casse près, corps). 195 scénarios, 1 119 requêtes reçues :
**0 écart**, 1 écart connu (ci-dessous), et les écarts voulus de `propose` et `help` vérifiés un à
un (29/11/2026 : 50 requêtes de help, 128 de propose, 97 réponses qui les citent, 1 `tools/list`,
4 lignes de `--list-tools`). Puis le vrai back-office Rust (banc PostgreSQL 16 dans son propre
BANC_DIR, compte IA créé par l'administrateur, une copie de la base par côté) : 35 messages (les
18 outils, des cas d'erreur, 9 propositions), sorties identiques une fois masqués les horodatages,
les identifiants et le `request_id` tiré par le hub, hors les 14 écarts voulus vérifiés : côté
Rust, 9 propositions refusées (400), 3 aides introuvables (404), aucune proposition en base ; côté
C, 3 propositions enregistrées (genre, base, params, titre, justification, pièces relus en base),
6 refusées par le hub pour la bonne raison, 3 aides en 200 (page `/aide`), et `proposals` qui
liste les 3 : **0 écart**. Le programme compilé sans assainisseurs a aussi été passé sous valgrind sur 26
scénarios (TLS et redirections compris) : 0 erreur, 0 fuite, 0 écart.

Constats sur le Rust (non corrigés dans le Rust, **corrigés dans le C** depuis le 29/11/2026,
décision du propriétaire : « en C, le but premier est de faire disparaître Rust ») : `propose`
envoie `kind`, `reason`, `mountpoint` et `payload`, alors que `POST /api/v1/agent/proposals`
(`NewProposal`, `api/agent.rs`) attend `kind`, `mountpoint`, `params`, `title`, `rationale` et
`evidence` : toute proposition est refusée (400 « missing field `title` ») ; l'outil `help` appelle
`/api/v1/help`, qui n'existe pas (404 « route inconnue »). Le hub n'a pas d'aide en JSON : son
manuel est la page publique `GET /aide` (français ; `/help` en anglais), sans paramètre, lisible
sans jeton, donc aussi avec un jeton `ai1.`.

### Écarts voulus de mh-mcp (améliorations sur le Rust)

| Outil | Rust (`mcp.rs`) | C (`mh-mcp`) | Vérifié par |
|---|---|---|---|
| `propose` | schéma `kind`, `reason`, `mountpoint`, `payload` ; corps `{kind, reason, mountpoint?, payload?}` : refusé par le hub (400) | schéma et description des champs du hub (`kind`, `title`, `rationale` requis ; `mountpoint`, `params`, `evidence`) ; corps : ces champs, pris tels quels dans les arguments quand ils y sont, rien d'autre ; le hub juge du reste | `test_mcp` (corps exact, corps vide `{}`) ; `compare_mcp.py` phase 1 (chaque requête : même ligne, mêmes en-têtes, corps Rust et C tirés du même appel) et phase 2 (propositions en base côté C, aucune côté Rust) |
| `help` | `GET /api/v1/help?q=…` : 404 | `GET /aide`, sans paramètre (le `q` n'existe plus) : la page HTML du manuel, tronquée à `RTKC_MCP_MAX_CHARS` comme toute réponse | `test_mcp` ; `compare_mcp.py` phase 1 (chemin attendu, aucune autre différence) et phase 2 (404 côté Rust, 200 et page « Aide — Hub de RTK Community » côté C) |

La table corrigée vit dans `tools/mcp_tools.py` (`CORRIGES`), lue aussi par `compare_mcp.py` : les
différences de ces deux outils doivent être exactement celles de la correction, et elles doivent
apparaître (une requête de `propose` ou de `help` identique des deux côtés est un écart). Le jour
où `mcp.rs` change pour l'un d'eux, `make mcp-tools-check` s'arrête et l'écart est à revoir.

### Écarts connus de mh-mcp

| Cas | Rust | C | Pourquoi |
|---|---|---|---|
| HUB_URL ou Location avec un hôte non ASCII | converti en punycode (UTS 46), puis la connexion est tentée | « builder error », rien n'est envoyé | les tables UTS 46 ne sont pas reprises (aucune bibliothèque ajoutée) ; jamais une adresse du hub ; scénario `url_hote_idna` marqué connu (vérifié présent à chaque passage) |
| Adresse `file:` avec lettre de lecteur Windows, ou relative | règles propres au schéma file | règles générales | refusée avant tout envoi des deux côtés ; seul le texte de l'erreur peut différer |
| En-têtes de réponse entre 417 792 octets et environ le double | dépend du découpage des lectures par hyper | refus au-delà de 417 792 | non déterministe côté Rust ; comparés : 300 000 (acceptés) et 4 000 000 (refusés) |
| Mandataire du système (HTTP_PROXY…) | suivi par reqwest | ignoré | le hub est sur le réseau local ; l'environnement du programme n'en porte pas |

## Vérification de bout en bout (priorité du propriétaire, 29/11/2026)

Chaque morceau du hub C a été prouvé seul contre le Rust. Ici on prouve la chaîne : d'abord les
essais d'intégration du hub Rust rejoués contre le hub C (étape 1, faite), puis le hub C complet à
la place du hub Rust, la Station et le rover C, la chaîne des corrections, et ces preuves dans la CI.

### Étape 1 — les essais d'intégration du Rust rejoués contre le hub C (29/11/2026)

```
cd c/rtkc-hub
make verif-integration RUST=…/target/debug/backoffice            # tout
make verif-integration RUST=… ESSAIS="f02 appairage_complet"     # quelques essais
make verif-integration RUST=… TABLEAU=../../docs/hub-c/verif-etape1-correspondance.md
python3 -I tools/verif_integration.py inventaire                  # les 411 vérifications des essais Rust
```

Les quatre fichiers de `crates/hub/tests/` appellent le routeur du hub **dans leur propre
processus**, avec une configuration fabriquée et des pairs simulés par un en-tête d'essai. Le
pilote (`tools/verif_integration.py`, cadre `tools/verif_cadre.py`, scénarios
`tools/verif_essais.py`) rejoue chaque essai, dans l'ordre de ses requêtes, contre les **vrais
programmes** : le back-office Rust, puis `mh-backoffice` (avec `mh-poller`, compilés avec ASan et
UBSan), chacun sur sa copie de la base modèle du banc (`banc.py preparer`).

- **Espace privé, sans droits** : le pilote se relance sous `unshare -r -n -m -p` (aucun `sudo`).
  Réseau jetable où les adresses des pairs des essais (203.0.113.7, 192.0.2.54, 10.88.0.5,
  2001:db8::7…) sont posées sur `lo` : le client se présente au hub **depuis l'adresse même** que
  l'essai Rust simule. PostgreSQL démarre dans cet espace, sur 127.0.0.1. Rien ne sort de la
  machine ; à la fin, tout est arrêté et supprimé (`/var/tmp/hubc-verif`).
- **Réseaux Docker de F-01** : le hub est lancé dans une racine en mémoire faite de montages liés
  des dossiers de la machine, plus `/.dockerenv`, avec une paire veth (172.17.0.0/16 et
  172.31.254.0/29) : il lit ces réseaux dans `/proc/net/route`, comme dans un conteneur.
- **Essais « sans base »** : le vrai programme exige une base pour démarrer ; ses droits lui sont
  retirés ensuite (`REVOKE`), toute requête SQL échoue aussitôt.
- **Alerte `caster:down`** : le caster des hubs est un port fermé ; chaque hub lève l'alerte au
  2ᵉ échec de sa collecte des sessions, environ 5 s après son démarrage. Le pilote attend qu'elle
  soit levée avant de commencer l'essai (`attendre_caster_down`, 30 s au plus, sinon l'essai
  échoue), comme le banc avant un scénario sans faux caster. Sans cette attente, un essai d'à peu
  près 5 s relevait parfois la base d'un hub avant ce 2ᵉ passage et celle de l'autre après
  (écart « `caster:down` seulement côté Rust » sur `f06_journal_ordinaire…`, 02/12/2026). L'alerte
  reste comparée ; le rejeu complet prend environ 4 min de plus.
- **Ce qui est comparé entre les deux hubs** : chaque réponse (code, en-têtes utiles du banc, corps
  JSON comme donnée, texte comparé octet pour octet quand rien n'y est masqué) et, à la fin de
  chaque essai, le contenu de chaque table. Les valeurs tirées au hasard ou lues à l'horloge sont
  masquées par leur **forme** (identifiant `pr1.…`, jeton, horodatage, certificat PEM) ou par
  colonne, règles écrites dans `verif_cadre.py` (`MOTIFS_*`) et `verif_essais.py`
  (`REGLES_BASES`). Un arrêt non propre du hub C ou un rapport d'assainisseur compte comme un défaut.
- **Ce qui est refait de l'essai Rust** : chaque `assert!`, `assert_eq!`, `assert_ne!`, `.expect(`
  de l'essai a sa clé (`fichier::fonction#k`) et son contrôle dans le pilote, exécuté sur chaque
  hub. Le pilote échoue si une vérification Rust n'est ni refaite des deux côtés ni classée « sans
  objet » avec sa raison : un essai Rust qui gagne une vérification fait donc échouer le pilote
  tant qu'elle n'est pas reprise.

Tableau complet, une ligne par vérification Rust : [verif-etape1-correspondance.md](verif-etape1-correspondance.md)
(produit par le pilote).

| Fichier Rust | Essais | Rejoués | Vérifications | Refaites (Rust et C) | Sans objet | Contrôles par hub | Échanges comparés | Écarts Rust / C |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `liaison_station.rs` | 21 | 13 | 287 | 205 | 82 | 331 | 232 | 0 |
| `audit_exterieur.rs` | 9 | 9 | 38 | 34 | 4 | 46 | 62 | 0 |
| `securite_comptes.rs` | 8 | 8 | 85 | 84 | 1 | 124 | 105 | 0 |
| `flotte_empreinte.rs` | 1 | 0 | 5 | 0 | 5 | 0 | 0 | — |
| complément (pairs IPv4 projetés) | — | 1 | — | — | — | — | 29 | 0 |
| **Total** | **39** | **31** | **415** | **323** | **92** | **501** | **428** | **0** |

Résultat du 29/11/2026 (PostgreSQL 19.0, IPv6 disponible, gcc 14.2) : **501 contrôles sur 501 sur
chaque hub, 0 écart Rust / C**, bases identiques, aucun rapport d'assainisseur, arrêt propre du hub
C à chaque essai ; 2 min 10 s.

Non-régression des deux corrections du C, même jour, même machine : banc complet
(`banc.py comparer`, PostgreSQL 19.0) **126 scénarios, 4 217 requêtes, 4 217 réponses identiques,
bases identiques** (les deux scénarios `mfa_setup*` rejoués avec l'oracle des QR codes : 16
réponses vérifiées) ; `make check` (essais unitaires sous ASan et UBSan, `test_socle` : 542
vérifications) ; `make normes` (gcc-14 et clang-18, 191 + 50 fichiers, 0 avertissement) ;
`make valgrind` ; `fuzz_http` étendu aux adresses annoncées en IPv6 et en IPv4 projetée
(4,6 millions d'exécutions, aucun défaut). Contrôle du pilote lui-même : le hub Rust comparé à
lui-même donne 0 écart ; avant les corrections, le pilote signalait bien les deux écarts.

#### Sans objet (92 vérifications), par raison

| Raison | Nombre | Où cela se vérifie |
|---|---:|---|
| Essai de la Station face au hub scripté de l'essai (`faux_hub`) : aucun hub réel n'y répond (8 essais : appairage vu de la Station, annulation, hub saturé, coupure du tunnel, certificat étranger pendant la diffusion) | 52 | étape 3 (Station C et hub C) ; la part du hub de l'appairage est dans `appairage_complet…` et les quatre essais suivants |
| Fonctions de la Station (texte d'un refus, état de la liaison, journal des échanges, noms proposés, écriture des réglages, découverte du hub sur le réseau local) dans des essais par ailleurs rejoués | 20 | étape 3 |
| Préparation de l'essai Rust lui-même (serveur PostgreSQL de l'essai, port libre, configuration d'essai) | 10 | le pilote échoue s'il ne peut pas préparer sa base ou lancer un hub |
| Simulateur de flotte (`flotte_empreinte.rs`) : outil de charge jamais porté en C, aucun hub dans l'essai | 5 | — |
| Décodeur PPK appelé directement (`ppk::decode`, nombre d'époques de `ppk::decode_bounded`) : pas de route HTTP qui le montre | 4 | `tools/compare_gnss.py` (oracle, fonction contre fonction) |
| Compteur du hub scripté (`bearer_seen`) | 1 | — |

#### Adaptations (dites une à une dans `verif_essais.py`)

| Essai Rust | Dans l'essai | Dans le pilote | Pourquoi |
|---|---|---|---|
| tous | routeur dans le processus de l'essai, `Config` modifiée en mémoire | vrais programmes, mêmes réglages par leurs variables d'environnement | c'est l'objet de l'étape |
| `liaison_station` (garde du tunnel) | pair simulé par l'en-tête `x-essai-pair` | client connecté depuis cette adresse ; deux hubs, l'un écoute en IPv4, l'autre sur `[::]` (un écouteur n'est qu'IPv4 ou IPv6) ; certificat émis aussi pour `::1` | le vrai programme ne lit que l'adresse réelle de la connexion |
| `liaison_station` (AC épinglée, renouvellement) | client de la Station face à un hub scripté qui sert le certificat de `tls::ensure` | le vrai hub crée son AC et sert son certificat ; le pilote fait ce que fait la Station (AC épinglée, adresse vérifiée) ; renouvellement : hub relancé avec d'autres `HUB_TLS_SANS` | part du hub de ces deux essais ; ce que dit la Station : étape 3 |
| `liaison_station` (appairage) | `station_core::pairing::Session`, `Brute`, `LienHub` | les mêmes requêtes écrites en Python d'après `crates/station-core/src/pairing.rs` (clé Ed25519, engagement, code recalculé, AC épinglée, signatures, mêmes refus) | la Station C et la Station Rust elles-mêmes : étape 3 |
| `appairage_complet` (télémétrie) | `telemetry_body` d'une Station dont la chaîne est arrêtée | même corps, écrit à la main, état de la machine fixé | les deux hubs doivent recevoir le même corps |
| `la_station_trouve_le_hub…` | `pairing::resolve` | même parcours écrit en Python pour une adresse de la boucle locale | idem |
| `audit_exterieur` F-01 | extracteur `AuthUser` appelé directement | `GET /api/v1/me`, protégé par le même extracteur, qui rend le compte reconnu | pas d'extracteur sans route en boîte noire |
| `audit_exterieur` F-04 | `config::auth_off_refusal` | le programme lancé avec `HUB_AUTH=off` et `COMPOSE_PROFILES=public` refuse de démarrer et dit pourquoi ; avec `HUB_AUTH=on`, il démarre | idem |
| `audit_exterieur` F-06 | `ppk::decode_bounded` sur un journal forgé (20 000 époques à 500 Hz, un satellite) | service PPK (`POST /rover/ppk`) avec des journaux de `mh-gnss rover` : 501 époques à 500 Hz (refus « cadence »), 1 Hz et 20 Hz (acceptés jusqu'à la recherche de l'archive), 7 h (refus « 6 h ») | la borne se voit par le service qui l'applique |
| `securite_comptes` | comptes insérés avec `auth::hash_password` ; `securite::reset_password_local` | `hubctl user add` et `hubctl user passwd` de chaque côté (hubctl Rust, `mh-hubctl`) ; le compte `admin` du premier démarrage reçoit le mot de passe de l'essai | le premier démarrage du vrai programme crée `admin` |

#### Écarts trouvés par l'étape 1 et corrigés dans le C

| Cas | Rust | C avant | Correction | Essai permanent |
|---|---|---|---|---|
| Méthode refusée sur `/api/v1/rover/ppk`, `/api/v1/updates/releases/upload`, `/api/v1/receivers/firmwares/upload` (essai F-02 : pré-contrôle `OPTIONS` d'une page étrangère) | 405 d'axum, **sans corps** : ces trois routes sont déclarées sur le routeur extérieur de `mod.rs`, hors du `nest("/api/v1")` et de son `method_not_allowed_fallback` | 405 avec le corps JSON du document 5 | `src/router.c` (`mh_route_find`) : une route à limite de corps propre, au-delà des 256 Kio, n'est pas « de l'API » pour le 405 ; `tools/routes_rust.py` s'arrête si une route extérieure de l'API n'a pas de limite connue | `tests/test_socle.c` (`routeur`) ; cinq étapes du scénario `socle` du banc ; pilote F-02 |
| Pair `::ffff:a.b.c.d` (client IPv4 vu par un écouteur `[::]`), avec `HUB_TLS_ADMIN=vpn` : `::ffff:127.0.0.1` | 403 : `IpAddr::is_loopback` ne connaît que `::1` ; l'adresse reste telle quelle (`ConnectInfo`), chaque usage la ramène ou non à l'IPv4 | 200 : l'adresse était ramenée à l'IPv4 dès l'acceptation de la connexion, donc prise pour la boucle locale | `src/server.c` garde l'adresse brute ; `mh_peer_vpn_allowed` (`src/garde.c`) reprend `station::vpn_allowed` pour la garde de 8443 et les mises à jour par le tunnel ; `admin_allows` et `dev_admin` (`src/comptes.c`) ramènent à l'IPv4 comme `garde::canonical` ; texte de l'adresse comme `Ipv6Addr::fmt` (`mh_ipv6_text`) | `tests/test_socle.c` (`garde_du_tunnel`, 15 adresses) ; pilote : `administration_par_8443…` (quatre pairs projetés en plus de l'essai Rust) et l'essai complémentaire `pairs_ipv4_projetes_sur_un_ecouteur_ipv6` (HTTP des stations, mises à jour, mode sans connexion, adresse gardée avec une demande d'appairage, sessions) |

Le second écart touchait aussi, par la même cause, l'HTTP des stations depuis la boucle locale
(`HUB_STATION_HTTP=loopback`) et l'adresse gardée avec une demande d'appairage (`peer_ip`) sur un
écouteur `[::]` : comparés maintenant par l'essai complémentaire, 0 écart.

#### Écarts nommés et limites

- **Sans IPv6 sur la machine**, les pairs `2001:db8::7`, `::ffff:10.88.0.9` et `::1` ne sont pas
  rejoués (le pilote le dit en tête de sortie) ; les vérifications `#1` à `#3` de
  `administration_par_8443…` ne portent alors que sur les pairs IPv4. Le 29/11/2026 IPv6 était
  disponible : tout est rejoué.
- **PostgreSQL** : 19.0 (paquets pgdg extraits sans droits, `PG_BIN`). Le banc et le pilote
  marchent aussi avec une autre version (`PG_BIN`).
- **Non vérifié ici** : la Station et le rover eux-mêmes (étape 3), le vrai caster (étape 2), la
  charge. Les essais Rust classés « sans objet » ne sont pas rejoués par ce pilote.
- Le pilote demande un noyau qui autorise les espaces de noms d'utilisateur sans droits
  (`unshare -r`), `ip` (iproute2) et le module Python `cryptography`.

### Étape 2 — le hub C complet, avec le vrai caster, à la place du hub Rust (29/11/2026)

```
cd c/rtkc-hub
make verif-hub-complet RUST=…/target/debug/backoffice            # pile Rust contre pile C
make verif-hub-complet RUST=… TEMOIN=1                           # témoin : pile Rust contre pile Rust
```

Deux piles tournent côte à côte (`tools/verif_hub_complet.py`, même espace privé qu'à l'étape 1) :

| | Pile Rust | Pile C |
|---|---|---|
| Caster | `c_port/caster` (le vrai, le même programme) | `c_port/caster` |
| API, HTTPS, tâches de fond | `backoffice` | `mh-backoffice` + `mh-poller` |
| Contrôle qualité | `gnss-qc` | `mh-qc` |
| Relais transformateur | `gnss-transform` | `mh-transform` |
| Agent serveur | `hub-host` | `mh-host` |
| Serveur MCP | `rtkc-mcp` | `mh-mcp` |

Le caster est configuré comme `deploy/caster/` le configure (premier démarrage de
`entrypoint.sh` : sourcetable de départ, compte d'administration, blocklist), **sans le bloc
`proxy` vers un caster extérieur** ; chaque hub le pilote pour de vrai : fichiers régénérés,
rechargement et lecture par son API d'administration. Les programmes C sont compilés avec ASan et
UBSan. Chaque pile a sa copie de la base modèle.

Déroulé (le même des deux côtés, au même instant, environ 110 s) : l'administrateur crée deux bases
et un relais par l'API ; deux sources NTRIP se connectent à chaque caster avec les identifiants
que le hub vient de générer ; le contrôle qualité et le relais s'y branchent ; deux rovers aussi
(l'un sur la base, l'autre sur le flux du relais, chacun avec sa position GGA) ; 45 morceaux de
flux RTCM simulés (`mh-gnss`, 426 015 octets par base) sont poussés aux deux casters, un par
seconde ; l'agent serveur relève une machine factice (arbres de `tools/compare_host.py`) ; les
rovers puis les sources partent ; un compte IA interroge le serveur MCP.

Comparé entre les deux piles :

- chaque réponse de l'API (création des bases et du relais ; puis, flux en cours et sources
  parties : bases, fiche de chaque base, santé du flux, séries du contrôle qualité, positions,
  relais, sessions, état du caster, vue d'ensemble, alertes, serveur, statistiques, `/health`) ;
- les fichiers écrits pour le caster (`sourcetable.dat`, `source.auth`, `blocklist`) et ses
  réponses aux sources et aux rovers ;
- les octets reçus par chaque rover : le flux direct (égal à ce qui a été poussé, 426 015 octets)
  et le flux du relais, qui retire les éphémérides Galileo (326 655 octets, identiques à l'octet
  près des deux côtés) ;
- le contrôle qualité, comme `tools/compare_qc_service.py` (fenêtres de 10 s, ciel, positions,
  score des bases, alertes) ;
- les réponses du serveur MCP (`brief`, `bases`, `base`, `alerts`, `search`), lues comme données ;
- 80 tables ligne à ligne, et les tables écrites au fil de l'horloge (sessions, rovers, points
  GGA, mesures du serveur, rapports d'erreur du contrôle qualité et du relais) par leur contenu
  stable ; position d'un rover arrondie à 0,1° en fin de session des deux côtés (RGPD).

Résultat du 29/11/2026 (PostgreSQL 19.0) : témoin Rust contre Rust **0 écart** ; pile Rust contre
pile C **0 écart**, 0 défaut (aucun rapport d'assainisseur, arrêt propre de `mh-backoffice`,
`mh-qc`, `mh-transform`), trois passages de suite (46 relevés comparés par passage, 16 fenêtres
de contrôle qualité, 80 tables ligne à ligne).

#### Ce qui est masqué, et pourquoi (réglé sur le témoin Rust contre Rust)

Deux piles identiques ne donnent pas les mêmes valeurs pour ce qui est lu à l'horloge ou compté
au fil de l'eau. La liste a été trouvée avec le passage témoin, où tout le reste est égal :

| Valeur | Pourquoi elle varie |
|---|---|
| horodatages, identifiants tirés au hasard, mots de passe générés | horloge et aléa de chaque hub (leur forme reste vérifiée) |
| `last_by_type`, `age_s`, `last_seen_age_s` | heure de réception à la milliseconde, âge à l'instant de la lecture |
| sessions : numéro, port, octets, durée, délai aller-retour ; `rx_bytes`, `tx_bytes` ; compteurs du caster (`npackets`, métriques) | compteurs du caster relevés toutes les 5 s par chaque hub, à son instant |
| session « en cours d'ouverture » (`kind` « starting ») | connexion saisie ou non par le relevé des 5 s entre son acceptation et sa requête |
| `last_qc.id` | deux bases closent leur fenêtre au même instant : l'ordre d'écriture dépend de l'ordonnancement (le contenu des fenêtres est comparé) |
| taille de la base PostgreSQL et de ses tables | fichiers de PostgreSQL |
| espace libre du disque (`free_bytes`, `used_pct`) | vrai disque de la machine d'essai, lu par l'agent à chaque relevé |
| rapports d'erreur des 24 h : ordre et compteur | le relais sans source réessaie à son rythme |
| compteurs du texte d'état du relais (« N trames relayées, N filtrées… ») | instantané écrit à la première lecture qui suit chaque minute de l'horloge propre au relais ; le flux relayé est comparé à l'octet près |

Quatre réglages du scénario évitent des différences d'ordonnancement, sans rien masquer : chaque
programme de contrôle qualité compte ses fenêtres de 10 s depuis l'instant où il s'est branché sur
le flux, à quelques dizaines de millisecondes près d'une pile à l'autre : chaque flux est donc
poussé au rythme des fenêtres de son propre contrôle qualité (premier morceau une demi-seconde
après une frontière, de même rang des deux côtés), sinon un morceau bascule parfois d'une fenêtre
à la suivante d'un seul côté ; les
requêtes commencent 6 s après le démarrage (`mh-poller` est un programme à part, lancé par
`mh-backoffice` : son premier tour suit de une à trois secondes celui du Rust) ; les lectures
sont faites après le tour de la minute (surveillance des bases), attendu des deux côtés ; les
deux sources partent à trois secondes d'écart (deux fins simultanées sont signalées dans un
ordre quelconque, et le dernier rapport de même empreinte remplace le texte du précédent).

#### Limites

- Un seul scénario, court : deux bases locales, un relais, deux rovers. Pas de VBS (`vbsd`), pas
  de caster amont ni de base distante, pas de WebSocket ni d'HTTPS dans cette étape (comparés au
  banc et à l'étape 1), pas de charge.
- `gnss-ppp` et `gnss-ssr` ne sont pas dans les piles (hors du port C du back-office).
- La liste des outils du serveur MCP (`tools/list`) n'est pas demandée : elle diffère à dessein
  (`propose`, `help`), écart voulu vérifié par `tools/compare_mcp.py`.
- Rien n'est en service : le hub C n'a remplacé le hub Rust que dans cet essai.

### Étape 3, premier volet — la Station C autonome, sans hub ni caster d'origine (29/11/2026)

Complément demandé par le propriétaire le 29/11/2026. Les programmes sont ceux de `c_port`
(`rtkc-station`, compilé avec ASan et UBSan) et de `crates/station` ; le pilote est
`c/rtkc-hub/tools/verif_station.py`.

```
cd c_port && make BUILD=build-station17/e2e-asan OPT="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all" \
     LDFLAGS="-fsanitize=address,undefined" build-station17/e2e-asan/rtkc-station
cd ../c/rtkc-hub && make verif-station-autonome RUST=…/target/debug/backoffice     # Station Rust à côté
make verif-station-autonome RUST=… TEMOIN=1                                             # témoin Rust contre Rust
```

Les deux Stations tournent côte à côte dans l'espace réseau privé : **il n'y existe aucun hub**, et
rien ne peut sortir de la machine. Chacune lit un faux récepteur (TCP, flux RTCM simulé qui
franchit une heure ronde) et sort : un serveur TCP local, un caster NTRIP local, une source NTRIP
vers un caster quelconque (faux caster du pilote, sur 127.0.0.1), des fichiers RTCM horaires et du
RINEX. Trois configurations : sans aucune liaison `[[hub]]` ; avec une liaison vers une adresse
où rien n'écoute (jeton et AC présents) ; en mode pro (`mode = "pro"`).

| Ce qui est vérifié sur chaque Station | Résultat (Rust et C) |
|---|---|
| Prête (interface locale qui répond) en moins de 15 s, sans hub | oui, dans les trois configurations |
| Hub injoignable : la Station démarre et diffuse quand même ; l'état dit la liaison en échec, elle réessaie | oui |
| Interface locale : `/health`, premier mot de passe, réglages (mode simple ou pro), configuration, page d'accueil ; réglages refusés sans mot de passe | oui |
| Serveur TCP local, caster local, caster quelconque : le même flux à l'octet près, fait uniquement de trames du récepteur, intactes | oui (180 611 octets servis pour 193 692 reçus : la Station retire une partie du flux, la même des deux côtés) |
| Fichier RTCM horaire et RINEX (observation et navigation) écrits | oui |
| Avertissement « fichier de secret lisible par d'autres comptes » au journal | oui (après correction du C, voir plus bas) |
| Aucun rapport d'assainisseur (Station C) | oui |

Comparé entre les deux Stations : réponses de l'interface locale, état (`/api/status`), octets de
chaque sortie, demande envoyée au caster quelconque, liste et contenu des fichiers écrits (RINEX
décompressé). Résultat : témoin Rust contre Rust **0 écart** ; Station Rust contre Station C
**122 contrôles, 0 écart, 0 défaut, cinq passages de suite**.

**Écart trouvé et corrigé dans la Station C.** `Secret::load` (`config.rs`,
`warn_if_readable_by_others`) avertit quand un fichier de secret (mot de passe d'un caster, jeton
du hub) laisse un droit au groupe ou aux autres : « le fichier de secret … est lisible par
d'autres comptes (chmod 600 conseillé) ». Avec une liaison au hub qui accepte les rapports, cet
avertissement part au hub (`POST /api/v1/reports`). La Station C ne disait rien et n'envoyait
rien : trouvé par le compteur `reports_dropped` (1 en Rust, 0 en C, hub injoignable). Corrigé :
`st_secret_load` (`c_port/station/src/st_secret.c`, fonction d'avertissement donnée par
l'exécutable : journal et `st_hub_report`), et la file des rapports est ouverte avant la lecture
du jeton, comme dans le Rust (`st_hub_link_start`). Essais : `c_secret_lisible`
(`c_port/station/tests/c_station.c`) et le pilote (nombre d'avertissements au journal, compteur
de rapports).

**La Station n'a pas de sortie NMEA**, ni en Rust ni en C : les sorties d'une chaîne sont `ntrip`,
`ntrip_caster`, `serial`, `tcp_server`, `file` et `rinex` (`config.rs`) ; le NMEA est une sortie
du rover. Le pilote le vérifie : une sortie « nmea » est refusée par `--check`, de la même façon
des deux côtés.

Écart nommé : `bytes_sent` de la sortie RINEX compte les octets des fichiers `.gz` ; zlib (C) et
flate2 (Rust) ne compressent pas à l'octet près de la même façon (0,3 % d'écart en taille), le
contenu décompressé est identique. Valeurs masquées parce qu'elles dépendent de l'horloge ou d'un
aléa (réglées sur le témoin) : instants et durées (clés en `_ms`, `_at`, `_s`, `_utc`),
identifiant de session, ports propres à chaque Station (remplacés par leur rôle), nombre d'essais
de liaison au hub (`requests` : le recul entre deux essais porte un aléa), retard affiché entre
l'heure des époques simulées et l'horloge, mémoire libre et charge de la machine d'essai
(`mem_available_mb`, `load1`). Le compteur `reports_dropped` (rapports non remis au
hub injoignable) est comparé comme « au moins un » : au démarrage, la Station Rust émet ses trois
avertissements « fichier de secret lisible » depuis des tâches différentes, à la même
milliseconde, et seuls ceux émis après l'ouverture de sa file de rapports comptent (1 au calme,
2 ou 3 vus machine chargée, d'un passage à l'autre) ; la Station C, à un seul fil, en compte
toujours 1.

Limites : mode pro essayé par `mode = "pro"` (pas par l'édition Master, ni par le branchement d'un
second récepteur) ; entrée TCP seulement (les entrées série, NTRIP et fichier sont comparées par
`c_port/station-chaines/banc/chaines.py`) ; la page de réglages est lue, pas modifiée (les
écritures sont comparées par `station-appairage/banc/apply.py`).

### Étape 3, second volet — Station C et rover C avec le hub C et le vrai caster (29/11/2026)

Deux piles complètes tournent côte à côte dans l'espace réseau privé (rien ne sort de la machine) :

```
pile Rust : caster + hub Rust (backoffice, contrôle qualité, relais) + Station Rust + rover Rust
pile C    : caster + hub C (mh-backoffice, mh-poller, mh-qc, mh-transform) + Station C + rover C
```

Le caster est le vrai caster du dépôt (`c_port/caster`), le même des deux côtés. La Station C et le
rover C sont compilés avec ASan et UBSan. Le pilote est `c/rtkc-hub/tools/verif_station_chaine.py` :

```
make verif-station-chaine RUST=…/target/debug/backoffice            # pile Rust contre pile C
make verif-station-chaine RUST=… TEMOIN=1                            # témoin : deux piles Rust
```

Le même déroulé est joué sur les deux piles, au même instant. Chaque ligne est vérifiée sur
chaque pile, et tout ce qui est relevé (réponses de la page de la Station, réponses du hub, octets
reçus, états, fichiers écrits) est comparé entre les deux piles.

| Ce qui est joué, avec les vrais programmes | Résultat (pile Rust et pile C) |
|---|---|
| **Demande annulée** sur la page de la Station (adresse du back-office tapée telle quelle : la Station trouve seule l'adresse HTTPS d'appairage) : le hub la voit annulée, « décidée par la Station » ; suivi ensuite : 404 `no_pairing` | oui |
| **Adresse où rien n'écoute** : « aucun Hub de RTK Community ne répond… » | oui |
| **Machine intercalée** entre la Station et le hub (elle termine le TLS avec son propre certificat et relaie au vrai hub) : la Station refuse (`hub_certificate`), ne confie qu'une requête et ne révèle pas son aléa | oui |
| **Machine intercalée qui remplace aussi l'AC annoncée** : son certificat passe, mais le code calculé par le hub n'est plus celui de la Station : abandon (`hub_code_mismatch`), rien n'est confirmé | oui |
| **Hub saturé** (trois demandes en attente pour la même adresse) : la Station répond 429 `hub_busy` et dit quoi faire ; l'opérateur refuse les demandes en attente | oui |
| **Appairage** par la page « Relier au hub » (adresse copiée du navigateur), accepté par l'opérateur avec le code lu sur la Station ; la Station enregistre sa liaison, confirme et sort avec le code 76 ; réglages réécrits (liaison au hub, sortie vers le caster du hub) | oui |
| **Télémétrie** activée par la page des réglages (202, sortie 76, relance) ; elle arrive au hub (jeton utilisé, `telemetry_at`, ligne en base) | oui |
| **Flux de corrections** : la Station pousse le flux de son récepteur au caster du hub ; un client NTRIP du caster, la **passerelle WebSocket** du hub (ticket d'un appareil de rover) et le **rover** (qui l'écrit à son récepteur) reçoivent le même flux, à l'octet près, fait de trames du récepteur intactes | oui, et les mêmes octets dans les deux piles |
| Le rover sert le NMEA de son récepteur ; le hub connaît la session et la position du rover | oui |
| **Mise à jour de la Station par le hub** (contrat 17) : version déposée et signée par le hub (clé remise à la Station à l'appairage), plan de déploiement, annonce, téléchargement, installation, sortie avec le code 75, relance par le **vrai lanceur** (`deploy/station/station-launcher.sh`), confirmation au hub ; plan terminé, version connue du hub, marqueur archivé | oui (après correction du hub C, voir plus bas) |
| **Hub arrêté** : la Station signale une erreur « réseau », diffuse toujours (sortie vers le caster connectée, client servi) ; **hub revenu** : elle se relie seule, l'erreur s'efface | oui |
| **Hub revenu avec le certificat d'une autre AC** : liaison en erreur « certificat du hub refusé », le jeton de la Station n'est jamais présenté à ce hub, la Station diffuse toujours ; l'AC d'origine revenue, la liaison reprend | oui |
| **Station à trois récepteurs** (mode pro) : une seule demande, un seul code ; le hub propose les trois noms repris des casters de la Station et lit les modèles des récepteurs ; acceptation telle quelle : trois bases, trois jetons ; la Station écrit ses trois liaisons (réglages comparés au mot près, secrets en 0600) | oui |
| Aucun rapport d'assainisseur (hub C, Station C, rover C) ; arrêts propres | oui |

Résultat : témoin (deux piles Rust) **0 écart** ; pile Rust contre pile C **62 contrôles par
pile, 70 relevés comparés, 0 écart, 0 défaut**, trois passages de suite (et `make verif-integration` : 33 essais, 446 échanges, 0 écart).

**Deux écarts trouvés et corrigés dans le hub C.**

1. *Lectures longues.* `GET /api/v1/station/events` et `GET /api/v1/rover/events` font attendre la
   Station ou le rover jusqu'à 60 s. Dans le hub C, chaque attente gardait un des 8 fils de travail :
   huit Stations ou rovers en attente bloquaient tout le hub (20 s pour répondre à `/health` avec
   24 attentes), et un client parti gardait son fil jusqu'à l'échéance. Le Rust attend dans une
   tâche asynchrone. Corrigé : le gestionnaire rend son fil et sa connexion à la base entre deux
   vérifications (`mh_ctx_wait`, `src/server.c`, `src/routes_station.c`,
   `src/routes_rover_events.c`) ; jeton, quota et paramètres ne sont vus qu'une fois, comme dans le
   Rust. Essai `complement::lectures_longues_sans_bloquer_le_hub` (`make verif-integration`) :
   échoue sur l'ancien hub C (4 écarts), passe sur le hub corrigé.
2. *Version de la Station de plus de 16 Mio.* Le hub C acceptait le dépôt d'une version jusqu'à
   256 Mio, comme le Rust, puis répondait 404 « binaire absent » à la Station qui venait la
   chercher (et à l'opérateur) dès qu'elle dépassait 16 Mio, plafond par défaut de ses tampons : la
   mise à jour était notée en échec (« download: réponse 404 »). Corrigé (`mh_upd_read_file`,
   `MH_RESP_BODY_MAX`). Essai `complement::version_de_la_station_de_plus_de_16_mio`
   (`make verif-integration`) : version de 20 Mio déposée, annoncée, téléchargée en entier, en
   reprise (`Range`) et par l'opérateur ; échoue sur l'ancien hub C (23 écarts), passe sur le hub
   corrigé.

Vérifié aussi, sans écart : un hub à qui on demande l'arrêt pendant qu'une Station attend un
événement laisse finir cette attente, dans le Rust comme dans le C (27 s mesurées des deux côtés
pour 30 s d'attente).

**Les vérifications « côté Station » laissées à l'étape 1** (essais de `liaison_station.rs` qui
appellent le code de la Station) sont rejouées ici avec les vrais programmes :

| Essai Rust | Rejoué par |
|---|---|
| `appairage_nominal_meme_code_des_deux_cotes` | l'appairage (le hub n'accepte qu'avec le code lu sur la Station ; liaison remise, confirmation) |
| `la_station_ne_revele_rien_a_une_machine_intercalee` | la machine intercalée, certificat étranger à l'AC annoncée |
| `la_station_abandonne_si_le_code_du_hub_n_est_pas_le_sien` | la machine intercalée qui remplace l'AC |
| `annuler_sur_la_station_previent_le_hub` | la demande annulée |
| `hub_sature_la_station_dit_quoi_faire` | le hub saturé (un vrai refus 429 du hub, pas un faux hub) |
| `tunnel_coupe_la_station_diffuse_toujours_puis_se_relie_seule` | le hub arrêté puis revenu |
| `liaison_signale_un_certificat_etranger_sans_cesser_de_diffuser`, `la_station_refuse_un_certificat_etranger_a_l_ac_enregistree` | le hub revenu avec une autre AC |
| `base_tout_juste_reliee_sans_flux_analyse_la_station_se_dit_reliee` (#4), `appairage_complet…` (#39) | l'état de la Station relevé pendant le flux (liaison « ok », `no_observation` tant que le contrôle qualité n'a pas rendu sa première fenêtre) |
| `la_station_trouve_le_hub_sans_connaitre_le_port` (#6) | l'adresse du back-office tapée ou copiée du navigateur, et l'adresse où rien n'écoute |
| `trois_recepteurs_une_demarche_trois_bases_sans_saisie` | la Station à trois récepteurs |

Pas rejoué avec les vrais programmes : `la_station_refuse_une_ac_ou_un_code_changes_en_cours_de_route`
(il faut un hub qui change ses réponses en cours de suivi : seul un faux hub le fait ; l'essai Rust
reste la preuve) et la découverte des hubs du réseau local (`discover_in`, vérifications #7 à #9
de `la_station_trouve_le_hub…`).

Valeurs masquées ou écartées parce qu'elles dépendent de l'horloge ou d'un aléa (réglées sur le
témoin, chacune nommée dans le pilote) : celles du premier volet ; numéros de session (séquence que
chaque collecte du caster avance) ; compteurs lus à un instant (fenêtres de 10 s du contrôle
qualité, positions envoyées par le rover, charge et mémoire de la machine) ; « constats du flux »
recalculés chaque minute par la tâche de fond du hub (lequel est en base à un instant donné dépend
de deux horloges ; le calcul est comparé par le banc du hub, étape 1) ; valeurs mesurées par le
contrôle qualité (une époque sur la limite d'une fenêtre va d'un côté ou de l'autre : 58 époques
contre 57 vu en essai ; elles sont comparées à l'étape 2, envois calés sur les fenêtres) : ici
seule la liste des signaux mesurés est comparée ; événement « applied » reçu par la Station juste
avant ou juste après sa relance ; signatures, empreintes et dates des versions. Les bases des deux
piles sont relevées au même instant, tout encore en marche, avant les scénarios de mise à jour et
de coupure.

Limites : la version « mise à jour » est l'exécutable de la Station lui-même (sans ses symboles),
annoncé sous le numéro 0.1.1 : le chemin complet est prouvé, pas le passage à un code réellement
différent (la Station relancée rapporte donc 0.1.0, dans le Rust comme dans le C) ; retour
arrière après une mise à jour non confirmée : non joué ici (comparé par
`c_port/station-majour/banc/majour.py`) ; le rover se relie au hub par ses lectures longues et
reçoit ses corrections du caster en NTRIP : la passerelle WebSocket est essayée par un client du
pilote, comme le fait l'application web ; mise à jour du micrologiciel d'un récepteur (contrat
18) : non jouée ; un seul rover, une seule Station par pile.

### Étape 4 — la chaîne complète des corrections, de la Station au rover par la station virtuelle (29/11/2026)

```
récepteurs (réseau simulé, rejoué) → Station → caster → station virtuelle (VRS) → rover
                                                     └→ base la plus proche (NEAR) → client
```

Deux piles tournent côte à côte dans un espace réseau privé, sans hub (le caster est configuré à la
main, comme dans `scripts/e2e-repli-vrs.sh`) :

```
pile Rust : rejeu (gnss-vrs Rust) → Station Rust → caster → service VRS (gnss-vrs Rust) → rover Rust
pile C    : rejeu (gnss-vrs C)    → Station C    → caster → service VRS (gnss-vrs C)    → rover C
```

Le caster est le vrai caster du dépôt, le même des deux côtés, avec ses deux points de montage
virtuels : `VRS` (il demande la station virtuelle au service) et `NEAR` (base la plus proche). Le
pilote est `c/rtkc-hub/tools/verif_chaine_corrections.py` :

```
cd c_port && make build/gnss-vrs                      # station virtuelle en C
cargo build -p gnss-vrs                                # la même en Rust, et gnss-sim (réseau simulé)
cd c/rtkc-hub && make verif-chaine-corrections RUST=…/target/debug/backoffice
make verif-chaine-corrections RUST=… TEMOIN=1          # témoin : deux piles Rust
```

Les mêmes fichiers d'un réseau simulé de quatre bases (`gnss-sim network`, reproductible : losange
de 8 km de côté) sont rejoués des deux côtés à la même horloge (une époque de 30 s toutes les
0,5 s). `gnss-vrs repetition rejeu` joue les quatre récepteurs ; la Station (mode pro, quatre
chaînes) lit chaque récepteur sur son port et publie les quatre bases au caster ; le service
`gnss-vrs repetition reseau` s'y abonne, fixe le réseau, puis répond au caster pour chaque rover ;
le rover (faux récepteur NMEA, à 2,7 km de la base la plus proche) s'abonne à `VRS` ; un client
NTRIP s'abonne à `NEAR`.

| Ce qui est vérifié sur chaque pile | Résultat (Rust et C) |
|---|---|
| La Station (mode pro, quatre récepteurs) démarre et publie ses quatre chaînes au caster | oui |
| Le service de station virtuelle reçoit les quatre bases par le caster et fixe le réseau | oui (en moins de 150 s) |
| Le rover, abonné à `VRS`, reçoit la station virtuelle (position de référence 1005, antenne 1033, observations MSM7 GPS et Galileo) et l'écrit à son récepteur, sans trame perdue ni abîmée | oui |
| Le client abonné à `NEAR` reçoit la base la plus proche | oui |
| Le service sert sans interruption pendant la mesure (60 s, 120 époques) | oui |
| Aucun rapport d'assainisseur (Station C, rover C) ; tous les programmes en marche à la fin | oui |

Comparé entre les deux piles : la station virtuelle reçue par le récepteur du rover et la base la
plus proche reçue par le client, **époque par époque, à l'octet près** (les époques reçues des deux
côtés, sans la première ni la dernière) ; les messages hors observations (position, antenne) ; le
journal du service (bases, liaisons, satellites fixés, état de la sonde, pour chaque époque traitée
des deux côtés) ; l'état des quatre chaînes de la Station et celui du rover.

Résultat : témoin (deux piles Rust) **0 écart** ; pile Rust contre pile C **15 contrôles par pile, 7 relevés, 123 époques de station virtuelle et 122 de base la plus proche comparées à l'octet près, 126 lignes du journal du service, 0 écart, 0 défaut, quatre passages de suite**. Aucun écart du C
trouvé à cette étape.

Les états sont relevés sans leurs compteurs (octets, trames, positions envoyées) : le flux coule
pendant la lecture, et chaque rover s'est branché à sa seconde.

**Écart nommé (accord du propriétaire, 29/11/2026) : VBS de production — hors dépôt, sans version C.**
Le programme qui sert le point de montage `VBS` en service est `vbsd`, un programme extérieur
(millipede-vbs-service et MRTKLIB) : il n'est pas dans ce dépôt et n'a pas de version C. Il n'y a
donc rien à comparer pour lui, et cette étape ne le prouve pas. `c_port/vbs-plus` est un banc de
mesure, sans service réseau (sa sortie RTCM est marquée « à faire » dans son README). La station
virtuelle prouvée ici est celle du dépôt (`gnss-vrs`), en Rust et en C, branchée au caster par le
même contrat (bloc `vbs:`).

Limites, dites telles quelles :

- **Relais du hub** (`gnss-transform` / `mh-transform`) : comparé à l'étape 2 avec le vrai caster
  (flux relayé identique à l'octet près) ; il n'est pas rejoué ici derrière la Station.
- Le rejeu des récepteurs (`gnss-vrs repetition rejeu`) est lui aussi en Rust d'un côté, en C de
  l'autre ; le simulateur du réseau (`gnss-sim network`) n'existe qu'en Rust : il écrit les
  fichiers communs aux deux piles.
- Réseau simulé seulement (aucun jeu de données réelles de plusieurs bases dans le dépôt) ; pas de
  base déplacée, de station témoin ni de repli vers la base la plus proche (prouvés en Rust par
  `scripts/e2e-repli-vrs.sh`, et comparés C contre Rust autour d'un faux caster par
  `c_port/vrs/banc/repetition.py`).

### Étape 5 — ces preuves dans la CI (29/11/2026)

Workflow `.github/workflows/c23-preuves.yml`, outils installés par
`.github/scripts/c23-preuves-outils.sh` (gcc-14, clang-18, valgrind, bibliothèques du hub C,
PostgreSQL 19 depuis apt.postgresql.org, clé vérifiée par son empreinte). Deux tâches, sur une
machine Ubuntu 24.04 de GitHub, tout sur la boucle locale dans un espace réseau privé :

| Tâche | Quand | Ce qu'elle rejoue |
|---|---|---|
| « rapides » | chaque PR sortie du brouillon qui touche `c/rtkc-hub`, `c_port` ou `crates/hub` ; chaque poussée sur `main` ; à la demande | `make normes` (gcc-14 et clang-18, `-Werror`), `make check` (essais du hub C, ASan et UBSan), `make verif-integration` (les essais d'intégration du hub Rust rejoués contre le hub C : 33 essais, étape 1) |
| « chaînes » | une fois par semaine, le dimanche, si `main` a changé dans les 7 jours ; à la main (`workflow_dispatch`) | `make verif-hub-complet` (étape 2), `make verif-station-autonome` et `make verif-station-chaine` (étape 3), `make verif-chaine-corrections` (étape 4) |

Les bancs de chaînes durent (une vingtaine de minutes, plus la construction des programmes Rust et
C) : ils ne partent pas à chaque PR, les minutes d'Actions étant comptées (AGENTS.md § 3), et
seulement une fois par semaine (décision du propriétaire du 29/11/2026). En cas
d'échec, les relevés des deux côtés sont gardés sept jours en pièce jointe de l'exécution.

Vérifié sur la machine de développement : les quatre cibles `make` des chaînes, appelées comme le
workflow les appelle (`RUST=…/target/debug/backoffice`, tout le reste par défaut), passent avec
0 écart ; le fichier du workflow se lit comme du YAML valide, le script d'outils passe `bash -n`,
l'empreinte de la clé de PostgreSQL est celle de la clé téléchargée.

**Pas vérifié : l'exécution sur GitHub.** Une PR en brouillon ne lance aucune tâche, et les minutes
sont comptées : le workflow n'a encore jamais tourné. Points à surveiller à sa première exécution :
l'installation de PostgreSQL 19, le réglage `kernel.apparmor_restrict_unprivileged_userns=0`
(sans lui, Ubuntu 24.04 refuse `unshare -r` à un compte ordinaire), la place disque (les programmes
Rust en mode débogage), et la durée de la tâche « chaînes » sur deux cœurs.

Pas dans cette étape : les corpus d'oracle de `c_port` (`make test`), parce que celui de la Station
échoue aujourd'hui avec le Rust courant (tables Unicode à régénérer, voir la PR de l'étape 3) ; ils
entreront avec la PR qui régénère ces tables.

### Étapes suivantes (à faire, une PR par étape)

2. Fait (ci-dessus).
3. Fait (les deux volets ci-dessus, complément « Station autonome » compris).
4. Fait (ci-dessus). Écart nommé : VBS de production (`vbsd`), hors dépôt, sans version C. Relais du hub comparé à l'étape 2.
5. Fait (ci-dessus) pour les bancs ; reste à faire tourner une première fois sur GitHub, et à y ajouter les corpus d'oracle de `c_port` une fois les tables Unicode de la Station régénérées.

## Recherche : un rapport d'erreur en trop côté C (corrigé le 04/12/2026)

**Constat** (banc `recherche`, déjà sur `main`) : requête 25 « numéro de session » (`q=01`,
opérateur) : `/corps/total` Rust 3, C 4. Le C rendait en plus un groupe « Rapports d'erreur » avec
le rapport « points de montage virtuels du caster : accès refusé par le caster (HTTP 401) … »
(code `rtkc_hub::virtuels`), trouvé par la recherche parce que « 4**01** » contient « 01 ».

**Cause** : ce n'était pas `routes_search.c` (requêtes et regroupement identiques au Rust). Le
relevé des points de montage virtuels (`src/virtuels.c`, propre au hub C, fait par mh-poller)
écrit un avertissement quand le caster refuse `GET /adm/api/v1/virtual` ; comme tout
avertissement du hub C, il devenait un rapport dans `error_reports` (`src/journal.c`). Le hub Rust
n'a pas ce relevé, donc jamais ce rapport. Au banc, le faux caster ne lit les identifiants que dans
l'adresse et répond 401 à l'en-tête `Authorization: Basic` ; un vrai caster qui ne connaît pas
`/virtual` ferait de même apparaître un rapport que le Rust n'a pas.

**Correction** (le C suit le Rust, aucune fonction nouvelle en Rust) : `mh_journal_code` exclut le
module `rtkc_hub::virtuels`, comme il exclut déjà les alertes. L'avertissement reste dans le
journal du programme, et l'état du relevé avec sa raison reste dans `settings` (`caster:virtual`),
montré par l'onglet Caster › Points virtuels. Essai : `tests/test_poller.c` (`virtuels.c` exclu ;
`virtuel.c` et `virtuels2.c` gardés).

**Preuves** (PostgreSQL 16 jetable sur 127.0.0.1, `BANC_DIR=/var/tmp/banc-recherche`) :
- `main` sans la correction : écart de la requête 25 trois fois sur trois ;
- avec la correction : `banc.py comparer … recherche` trois fois de suite : 33/33 identiques, base
  identique, fichiers du caster identiques, 0 écart ; scénarios voisins `rapports`, `caster`,
  `caster_absent`, `caster_illisible`, `surveillance`, `moteur_sourcetable` : 188/188, 0 écart ;
- `make normes` (gcc-14, clang-18) et `make check` propres.

**Écarts de tables signalés le 04/12** (`station_state`, `station_events`, `alerts`, `base_watch`) :
non reproduits. Six passages au calme (trois sur `main`, trois avec la correction) donnent tous
« base identique ». Ces tables sont écrites par les tâches de fond (mh-poller d'un côté, tâches du
back-office Rust de l'autre) : ce sont des écarts **de temps** (un tour de fond passé d'un côté et
pas encore de l'autre, machine chargée), pas une différence de comportement. Piège vu en
reproduisant : un `banc.py preparer` interrompu (ici, chemin relatif du binaire Rust introuvable)
laisse un modèle sans tables, que les `preparer` suivants disent « déjà préparé » ; chaque hub
migre alors sa propre base et tire ses propres secrets (écart sur la ligne `EPH:hub` de
`source.auth`). Remède : `banc.py arreter`, puis `preparer` avec un chemin absolu.

## Routes

Produit depuis `tools/routes_rust.py` (270 routes). Étapes selon
[estimation.md](estimation.md) : 0 socle, 1 comptes, 2 bases/flux/caster, 3 alertes, 4 API des
stations, 5 utiles, 6 moteur GNSS, 7 accessoires.

### Étape 0

| Route | Rust | État | Scénarios | Écarts connus |
|---|---|---|---:|---|
| `GET /health` | `core::health` | équivalent prouvé | 18 | branche « caster joignable » comparée avec le faux caster (scénarios caster) |
| `GET /.well-known/rtkc-hub` | `core::well_known` | équivalent prouvé | 3 | sans HUB_TLS_BIND seulement (pairing_url nul) |

### Étape 1

| Route | Rust | État | Scénarios | Écarts connus |
|---|---|---|---:|---|
| `POST /api/v1/auth/login` | `core::login` | équivalent prouvé | 182 | to_lowercase des identifiants approché par towlower (cas spéciaux Unicode : sigma final, « İ ») |
| `GET /api/v1/auth/forgot` | `password::options` | équivalent prouvé | 3 |  |
| `POST /api/v1/auth/forgot` | `password::forgot` | équivalent prouvé | 41 | complet (compte, verrou par compte, lien, jeton) ; courriel : C plus strict pour les adresses hors du sous-ensemble repris ; smtps://, STARTTLS et identifiants SMTP repris (#283) ; lecture des réponses SMTP de lettre 0.11.24 (lot 7) |
| `POST /api/v1/auth/reset` | `password::reset` | équivalent prouvé | 6 |  |
| `POST /api/v1/auth/logout` | `core::logout` | équivalent prouvé | 4 |  |
| `GET /api/v1/auth/totp` | `mfa::status` | équivalent prouvé | 7 |  |
| `POST /api/v1/auth/totp/setup` | `mfa::setup` | équivalent prouvé | 19 | QR code : 5 718 cas identiques à la crate qrcode (compare_mfa.py) ; au banc, chaque QR code recalculé par l'oracle |
| `POST /api/v1/auth/totp/enable` | `mfa::enable` | équivalent prouvé | 8 |  |
| `POST /api/v1/auth/totp/disable` | `mfa::disable` | équivalent prouvé | 3 |  |
| `POST /api/v1/auth/totp/recovery` | `mfa::recovery` | équivalent prouvé | 2 |  |
| `POST /api/v1/users/{id}/totp/reset` | `mfa::admin_reset` | équivalent prouvé | 5 | HUB_MFA=required rejoué (comptes_mfa_requise) |
| `GET /api/v1/me` | `core::me` | équivalent prouvé | 13 |  |
| `POST /api/v1/me/password` | `core::change_password` | équivalent prouvé | 5 |  |
| `GET /api/v1/me/sessions` | `core::my_sessions` | équivalent prouvé | 1 |  |
| `POST /api/v1/me/sessions/revoke-all` | `core::close_all_sessions` | équivalent prouvé | 1 |  |
| `DELETE /api/v1/me/sessions/{id}` | `core::close_session` | équivalent prouvé | 1 |  |
| `GET /api/v1/me/channels` | `core::my_channels` | équivalent prouvé | 6 |  |
| `PATCH /api/v1/me/channels` | `core::set_my_channels` | équivalent prouvé | 12 |  |
| `GET /api/v1/users` | `core::list_users` | équivalent prouvé | 8 |  |
| `POST /api/v1/users` | `core::create_user` | équivalent prouvé | 135 |  |
| `PATCH /api/v1/users/{id}` | `core::update_user` | équivalent prouvé | 32 | mises à jour partielles (sans transaction) comme le Rust |
| `DELETE /api/v1/users/{id}` | `core::delete_user` | équivalent prouvé | 12 |  |

### Étape 2

| Route | Rust | État | Scénarios | Écarts connus |
|---|---|---|---:|---|
| `POST /api/v1/register` | `bases::register` | équivalent prouvé | 22 | mot de passe vérifié en base et dans source.auth ; jeton vérifié par la télémétrie |
| `POST /api/v1/ingest/telemetry` | `bases::telemetry` | équivalent prouvé | 68 |  |
| `GET /api/v1/overview` | `core::overview` | équivalent prouvé | 5 |  |
| `GET /api/v1/caster/status` | `core::caster_status` | équivalent prouvé | 12 |  |
| `POST /api/v1/caster/reload` | `core::caster_reload` | équivalent prouvé | 16 | erreurs du caster : messages de reqwest reproduits pour « injoignable », statut HTTP, JSON illisible ; autres erreurs (base, disque) non comparées |
| `GET /api/v1/ws` | `core::ws` | équivalent prouvé | 21 | trame ou message reçus bornés à 1 Mio (tungstenite : 16 et 64 Mio) ; client trop lent (4 Mio en attente) : événements perdus, comme un récepteur en retard du canal broadcast |
| `GET /api/v1/bases` | `bases::list` | équivalent prouvé | 35 |  |
| `POST /api/v1/bases` | `bases::create` | équivalent prouvé | 46 | mot de passe de source tiré au hasard : vérifié en base et dans source.auth (empreinte recalculée) |
| `GET /api/v1/monitoring` | `bases::monitoring` | équivalent prouvé | 6 | erreur de PostgreSQL sur un instantané illisible : 500 des deux côtés |
| `POST /api/v1/bases/bulk` | `bases::bulk` | équivalent prouvé | 30 | ordre des mountpoints d'un filtre : celui de PostgreSQL (sans ORDER BY, comme le Rust) |
| `GET /api/v1/bases/{mp}` | `bases::get_one` | équivalent prouvé | 17 | `%00` dans le chemin : 500 comme le Rust (le C coupait le texte au zéro avant #283) |
| `PATCH /api/v1/bases/{mp}` | `bases::update` | équivalent prouvé | 51 | `decipede` (serde_json::Value) : nombre u64 au-delà de i64 relu en réel (jansson), clé en double : la dernière gagne sans erreur (comme Value) |
| `DELETE /api/v1/bases/{mp}` | `bases::archive` | équivalent prouvé | 6 | suite vers le caster détachée (fil compté, attendu à l'arrêt) |
| `POST /api/v1/bases/{mp}/state` | `bases::set_state` | équivalent prouvé | 18 | coupures (/net puis /drop) comparées une à une |
| `POST /api/v1/bases/{mp}/credentials` | `bases::regenerate_credentials` | équivalent prouvé | 9 | mot de passe vérifié en base et dans source.auth |
| `GET /api/v1/bases/{mp}/qc` | `bases::qc_series` | équivalent prouvé | 42 |  |
| `GET /api/v1/bases/{mp}/sky` | `bases::sky` | équivalent prouvé | 43 |  |
| `GET /api/v1/bases/{mp}/rtk` | `bases::rtk_series` | équivalent prouvé | 42 |  |
| `GET /api/v1/bases/{mp}/hybrid` | `bases::hybrid_series` | équivalent prouvé | 42 |  |
| `GET /api/v1/bases/{mp}/network` | `bases::network_series` | équivalent prouvé | 42 |  |
| `GET /api/v1/stats/rtcm` | `ops::stats_rtcm` | équivalent prouvé | 6 | nombre entier au-delà de i64 dans un instantané : relu en réel (jansson), comme pour decipede |
| `GET /api/v1/bases/{mp}/positions` | `bases::positions` | équivalent prouvé | 7 |  |
| `POST /api/v1/bases/{mp}/vpn` | `bases::vpn_create` | équivalent prouvé | 18 | clés x25519 tirées au hasard : masquées ; fichier des pairs comparé |
| `DELETE /api/v1/bases/{mp}/vpn` | `bases::vpn_delete` | équivalent prouvé | 8 |  |
| `GET /api/v1/vpn` | `bases::vpn_list` | équivalent prouvé | 9 |  |
| `GET /api/v1/benches` | `bases::list_benches` | équivalent prouvé | 4 |  |
| `POST /api/v1/benches` | `bases::create_bench` | équivalent prouvé | 16 |  |
| `GET /api/v1/benches/{name}` | `bases::get_bench` | équivalent prouvé | 4 |  |
| `GET /api/v1/sessions` | `ops::sessions` | équivalent prouvé | 18 | sessions écrites par mh-poller (scénario collecte) |
| `DELETE /api/v1/sessions/{caster_id}` | `ops::drop_session` | équivalent prouvé | 6 | réponse illisible du caster : 502 comparé |
| `GET /api/v1/rovers` | `rovers::list` | équivalent prouvé | 4 |  |
| `GET /api/v1/rovers/map` | `ops::rovers_map` | équivalent prouvé | 5 |  |
| `GET /api/v1/rovers/stats` | `rovers::stats` | équivalent prouvé | 17 | requête de plus de 4 000 octets : tableau constant (mh_qa) |
| `GET /api/v1/rovers/{id}` | `rovers::get_one` | équivalent prouvé | 15 |  |
| `POST /api/v1/rovers/{id}/drop` | `rovers::drop_rover` | équivalent prouvé | 10 | coupure par le faux caster comparée |
| `GET /api/v1/moderation/flags` | `rovers::flags` | équivalent prouvé | 14 |  |
| `GET /api/v1/moderation/flags/summary` | `rovers::flags_summary` | équivalent prouvé | 5 |  |
| `POST /api/v1/moderation/flags/{id}/ack` | `rovers::ack_flag` | équivalent prouvé | 6 |  |
| `GET /api/v1/moderation/blocks` | `rovers::list_blocks` | équivalent prouvé | 4 |  |
| `POST /api/v1/moderation/blocks` | `rovers::create_block` | équivalent prouvé | 24 | blocklist et rechargement comparés ; coupures des sessions du préfixe comparées |
| `DELETE /api/v1/moderation/blocks/{id}` | `rovers::lift_block` | équivalent prouvé | 6 |  |
| `GET /api/v1/moderation/journal` | `rovers::journal` | équivalent prouvé | 5 |  |
| `GET /api/v1/stats/network` | `ops::stats_network` | équivalent prouvé | 18 |  |
| `GET /api/v1/stats/bases/{mp}` | `ops::stats_base` | équivalent prouvé | 39 |  |
| `GET /api/v1/stats/export.csv` | `ops::stats_export` | équivalent prouvé | 9 |  |
| `GET /api/v1/alerts` | `ops::alerts` | équivalent prouvé | 21 | avancée de l'étape 3 (route seule ; les alertes des tâches de fond restent à convertir) |
| `POST /api/v1/alerts/{id}/ack` | `ops::ack_alert` | équivalent prouvé | 10 | avancée de l'étape 3 |
| `GET /api/v1/transforms` | `ops::list_transforms` | équivalent prouvé | 6 |  |
| `POST /api/v1/transforms` | `ops::create_transform` | équivalent prouvé | 42 | transform::Rules lu comme serde (deny_unknown_fields, [f64; 3], BTreeSet<u16>, BTreeMap<u16, u32> aux clés en texte) ; mot de passe de la cible tiré au hasard : masqué en base |
| `PATCH /api/v1/transforms/{id}` | `ops::update_transform` | équivalent prouvé | 9 | mises à jour séparées, sans contrôle d'existence, comme le Rust |
| `DELETE /api/v1/transforms/{id}` | `ops::delete_transform` | équivalent prouvé | 8 |  |
| `GET /api/v1/rtcm/inspect/{mp}` | `ops::inspect` | équivalent prouvé | 50 | client NTRIP v2 (`src/ntrip.c`, libevent) ; décodage complet par `c_port/src/gc_rtcm_full.c` (oracle : 1 000 512 cas) ; requêtes NTRIP reçues comparées ; noms d'hôte introuvables non rejoués (aucune requête DNS au banc) |
| `GET /metrics` | `core::metrics` | équivalent prouvé | 3 | réels écrits comme Display de Rust (plus court aller-retour, sans exposant) |

### Étape 4

| Route | Rust | État | Scénarios | Écarts connus |
|---|---|---|---:|---|
| `GET /api/v1/meta` | `station::meta` | équivalent prouvé | 5 | clé de publication (updates::signing_key) au format PKCS#8 v2 de ring, relue et écrite à l'identique (scénario stations_meta : clé tirée au hasard posée chez les deux hubs) ; forme v1 d'OpenSSL refusée comme ring |
| `GET /api/v1/station/status` | `station::status` | équivalent prouvé | 18 | extracteur Station (jeton st1, portées, quota par jeton) ; dates RFC 3339 de l'instantané lues comme chrono (U+2212, seconde intercalaire) |
| `GET /api/v1/station/generations` | `station::generations` | équivalent prouvé | 8 |  |
| `GET /api/v1/station/position-check` | `station::position_check` | équivalent prouvé | 5 | écart référence − 1005 par gc_enu_delta (c_port, identique à geo::enu_delta) |
| `GET /api/v1/station/position-check/history` | `station::position_history` | équivalent prouvé | 8 | hours=NaN : NaN gardé par f64::clamp, 503 des deux côtés |
| `GET /api/v1/station/stream-advice` | `station::stream_advice` | équivalent prouvé | 9 | signal_variants : un signal de 3 octets dont l'octet 2 coupe un caractère fait paniquer le Rust (c[..2]) ; le C l'écarte (voir écarts) |
| `GET /api/v1/station/fleet-context` | `station::fleet_context` | équivalent prouvé | 9 | cache de 30 s partagé par fichier (voir les écarts) |
| `GET /api/v1/station/events` | `station::events` | équivalent prouvé | 12 | attente (wait_s) dans le fil de travail, comme le Rust (sommeil d'une seconde par tour) |
| `GET /api/v1/station/metadata` | `station::metadata` | équivalent prouvé | 10 |  |
| `PUT /api/v1/station/metadata` | `station::metadata_put` | équivalent prouvé | 16 | contrôle du type d'antenne par l'ANTEX (HUB_ANTEX/PPP_ANTEX) non repris (voir écarts) ; banc sans ANTEX |
| `POST /api/v1/station/telemetry` | `station::telemetry` | équivalent prouvé | 52 | idempotence (Idempotency-Key, If-Match, rejeu avant préconditions) ; corps haché par PostgreSQL (bytea en texte \x…) |
| `POST /api/v1/station/reference-change` | `station::reference_change` | équivalent prouvé | 14 |  |
| `GET /api/v1/station/operations/{key}` | `station::operation` | équivalent prouvé | 21 | UUID lu comme uuid::Uuid::parse_str (simple, tirets, accolades, urn) |
| `GET /api/v1/bases/{mp}/station-tokens` | `station::list_tokens` | équivalent prouvé | 7 |  |
| `POST /api/v1/bases/{mp}/station-tokens` | `station::issue_token` | équivalent prouvé | 28 | identifiant et secret tirés au hasard : masqués |
| `DELETE /api/v1/station-tokens/{id}` | `station::revoke_token` | équivalent prouvé | 5 |  |
| `POST /api/v1/station-tokens/{id}/rotate` | `station::rotate_token` | équivalent prouvé | 7 | échéance du nouveau jeton : max(30, jours restants) calculé sur l'horloge de chaque hub |
| `GET /api/v1/station-invitations` | `invitations::list` | équivalent prouvé | 9 |  |
| `POST /api/v1/station-invitations` | `invitations::create` | équivalent prouvé | 32 | Body<Batch> en deny_unknown_fields, Vec<Entry> (MH_T_STRUCTVEC) et DateTime<Utc> lus comme serde ; empreinte canonique (rejeu, conflit) ; verrou consultatif |
| `DELETE /api/v1/station-invitations/{id}` | `invitations::revoke` | équivalent prouvé | 9 |  |
| `GET /api/v1/station-ca` | `station::station_ca` | équivalent prouvé | 18 | PEM lu comme la crate pem 4.0.0 (recherche naïve, en-têtes, base64 STANDARD strict) ; ServerBundle lu comme serde |
| `POST /api/v1/bases/{mp}/station-message` | `station::operator_message` | équivalent prouvé | 10 |  |
| `GET /api/v1/streams/{mp}/health` | `station::stream_health` | équivalent prouvé | 10 |  |
| `POST /api/v1/station-enrollment/{id}` | `invitations::claim` | équivalent prouvé | 30 | HTTPS seulement (pairing::tls_only) : banc avec AC et certificat d'essai communs (HUB_TLS_BIND) ; requêtes signées Ed25519 (OpenSSL contre ring) |
| `POST /api/v1/station-enrollment/{id}/confirm` | `invitations::confirm` | équivalent prouvé | 8 | HTTPS seulement ; expiration des reçus par mh-poller chaque seconde (pairing::spawn_expiry) |
| `POST /api/v1/pairing` | `pairing::open` | équivalent prouvé | 17 | HTTPS seulement ; Json<NewRequest> (rejets d'axum) ; position arrondie au centième ; plafonds (10 en tout, 3 par adresse) |
| `GET /api/v1/pairing` | `pairing::list` | équivalent prouvé | 4 |  |
| `GET /api/v1/pairing/{id}` | `pairing::poll` | équivalent prouvé | 7 | requête signée ; bloc [hub] (bases, identifiants de source) après acceptation |
| `POST /api/v1/pairing/{id}/reveal` | `pairing::reveal` | équivalent prouvé | 10 | code du § 20.2 (Crockford) identique ; validation automatique (zone, exclusions, plafonds, nom pris) et alertes |
| `POST /api/v1/pairing/{id}/confirm` | `pairing::confirm` | équivalent prouvé | 3 |  |
| `POST /api/v1/pairing/{id}/withdraw` | `pairing::cancel` | équivalent prouvé | 4 |  |
| `POST /api/v1/pairing/{id}/accept` | `pairing::accept` | équivalent prouvé | 12 | code saisi (casse, blancs, O/0, I/L/1) ; création des bases, identifiants de source et jetons tirés au hasard (masqués) ; to_lowercase Unicode des exclusions approché comme pour les identifiants |
| `POST /api/v1/pairing/{id}/refuse` | `pairing::refuse` | équivalent prouvé | 3 |  |
| `POST /api/v1/pairing/{id}/cancel` | `pairing_auto::cancel` | équivalent prouvé | 5 | jetons révoqués, bases créées archivées |
| `GET /api/v1/pairing/auto` | `pairing_auto::get_policy` | équivalent prouvé | 2 |  |
| `PUT /api/v1/pairing/auto` | `pairing_auto::put_policy` | équivalent prouvé | 9 | AutoPolicy en #[serde(default)] ; Vec<String> obligatoire (null refusé) ajouté au lecteur des corps |

### Étape 5

| Route | Rust | État | Scénarios | Écarts connus |
|---|---|---|---:|---|
| `GET /api/v1/reports` | `reports::list` | équivalent prouvé | 7 | tableaux text[] et jsonb[] de PostgreSQL relus ; comparé filtré par origine (le Rust écrit aussi ses avertissements, origine « hub ») |
| `POST /api/v1/reports` | `reports::post` | équivalent prouvé | 27 | station, appareil ou anonyme (empreinte de l'adresse), quota par heure, 32 Kio, serde_json seul (messages sans chemin ; uuid 1.29 : messages repris) ; expurgation et empreinte comparées à l'oracle (compare_reports.py) |
| `GET /api/v1/reports/export` | `reports::export` | équivalent prouvé | 3 | identifiants d'appareils remplacés par une empreinte |
| `PATCH /api/v1/reports/{fingerprint}` | `reports::set_status` | équivalent prouvé | 6 | note expurgée |
| `GET /api/v1/decipede/network` | `decipede::network_get` | équivalent prouvé | 13 | caster public et manifeste du firmware comparés sous 3 configurations |
| `POST /api/v1/decipede/network` | `decipede::network_create` | équivalent prouvé | 8 | jeton de réseau tiré au hasard : masqué dans config_url ; empreinte argon2 en base |
| `GET /api/v1/decipede/seen` | `decipede::seen_list` | équivalent prouvé | 3 |  |
| `DELETE /api/v1/decipede/seen/{id}` | `decipede::seen_delete` | équivalent prouvé | 6 |  |
| `GET /api/v1/decipede/{token}/config.json` | `decipede::config` | équivalent prouvé | 11 | jeton de réseau (argon2), quota par adresse, référence ECEF → latitude/longitude (port C de gnss_codec, to_radians puis to_degrees comme Geodetic), réglages ; If-None-Match non rejoué (l'etag contient le jeton propre à chaque hub) |
| `POST /api/v1/decipede/{token}/telemetry` | `decipede::telemetry` | équivalent prouvé | 9 | document 12, instant (entier ou texte lu comme chrono), rejeu, constats (inclinaison, PPS) |
| `GET /api/v1/decipede/{token}/firmware.json` | `decipede::firmware_manifest` | équivalent prouvé | 2 |  |
| `GET /api/v1/decipede/{token}/firmware/{name}` | `decipede::firmware_file` | équivalent prouvé | 4 | nom simple, etag |
| `GET /api/v1/updates/releases` | `updates::release_list` | équivalent prouvé | 5 | clé lue (créée si absente) comme ring ; déclarations de changement de clé |
| `DELETE /api/v1/updates/releases/{id}` | `updates::release_delete` | équivalent prouvé | 4 |  |
| `GET /api/v1/updates/releases/{id}/signed.json` | `updates::release_signed` | équivalent prouvé | 4 | JSON indenté de serde_json (to_vec_pretty), nom de fichier nettoyé |
| `GET /api/v1/updates/releases/{id}/binary` | `updates::release_binary` | équivalent prouvé | 2 | binaire comparé octet pour octet |
| `POST /api/v1/updates/signing-key/rotate` | `updates::rotate_key` | équivalent prouvé | 5 | clé préparée, déclaration en base, puis mise en service ; nouvelle clé tirée par chaque hub : signatures vérifiées par openssl |
| `GET /api/v1/updates/rollouts` | `updates::rollout_list` | équivalent prouvé | 3 |  |
| `POST /api/v1/updates/rollouts` | `updates::rollout_create` | équivalent prouvé | 40 | corps à #[serde(flatten)] (Plan relu depuis Content : messages sans chemin, « null ») ; DateTime<Utc> lu comme chrono (parse_rfc3339_relaxed, comparé à l'oracle) ; assign comparé à l'oracle |
| `GET /api/v1/updates/rollouts/{id}` | `updates::rollout_get` | équivalent prouvé | 5 |  |
| `POST /api/v1/updates/rollouts/{id}/cancel` | `updates::rollout_cancel` | équivalent prouvé | 4 |  |
| `POST /api/v1/updates/rollouts/{id}/resume` | `updates::rollout_resume` | équivalent prouvé | 3 |  |
| `GET /api/v1/updates/fleet` | `updates::fleet` | équivalent prouvé | 3 |  |
| `GET /api/v1/receivers/firmwares` | `receivers::firmware_list` | équivalent prouvé | 6 |  |
| `DELETE /api/v1/receivers/firmwares/{id}` | `receivers::firmware_delete` | équivalent prouvé | 7 | fiche gardée si commandée, fichier retiré |
| `GET /api/v1/receivers/updates` | `receivers::order_list` | équivalent prouvé | 5 | état « expired » et « stalled » calculés à l'heure du hub |
| `POST /api/v1/receivers/updates` | `receivers::order_create` | équivalent prouvé | 16 | Option<DateTime<Utc>> lu comme chrono ; violation d'unicité → 409 |
| `POST /api/v1/receivers/updates/{id}/cancel` | `receivers::order_cancel` | équivalent prouvé | 4 |  |
| `GET /api/v1/station/receiver-update` | `receivers::station_order` | équivalent prouvé | 6 | fonction fermée : 204 |
| `GET /api/v1/station/receiver-update/{id}/file` | `receivers::station_file` | équivalent prouvé | 6 |  |
| `POST /api/v1/station/receiver-update/{id}/report` | `receivers::station_report` | équivalent prouvé | 13 | alertes receiver:update levées et résolues (comparées) |
| `GET /api/v1/station/update` | `updates::station_update` | équivalent prouvé | 7 |  |
| `GET /api/v1/station/update/{id}/binary` | `updates::station_binary` | équivalent prouvé | 9 | Range « bytes=N- » lu comme usize::from_str |
| `POST /api/v1/station/update/{id}/report` | `updates::station_report` | équivalent prouvé | 13 | axum::Json seul (415/400/422) |
| `GET /api/v1/public-casters` | `public_casters::list` | équivalent prouvé | 9 |  |
| `POST /api/v1/public-casters` | `public_casters::create` | équivalent prouvé | 44 | domaine : str::parse::<IpAddr> repris par inet_pton (mêmes refus des zéros en tête) |
| `POST /api/v1/public-casters/{id}/actions` | `public_casters::action` | équivalent prouvé | 31 | énumération lue comme serde_json (texte ou objet {"variante": null}, messages de serde_path_to_error) |
| `GET /api/v1/public-casters/{id}/readiness` | `public_casters::readiness` | équivalent prouvé | 7 | Readiness écrit dans l'ordre des champs de la structure Rust (pas trié) |
| `POST /api/v1/public-casters/{id}/dns-access` | `public_casters::dns_access` | équivalent prouvé | 12 |  |
| `GET /api/v1/dns-credentials` | `dns_credentials::list` | équivalent prouvé | 6 |  |
| `POST /api/v1/dns-credentials` | `dns_credentials::create` | équivalent prouvé | 24 | coffre : HKDF-SHA256 et ChaCha20-Poly1305 d'OpenSSL ; le C ouvre les secrets scellés par le Rust et inversement (banc : dns_ouvrir, dns_sceller) |
| `POST /api/v1/dns-credentials/{id}/remove` | `dns_credentials::remove` | équivalent prouvé | 7 |  |
| `POST /api/v1/dns-credentials/{id}/check` | `dns_credentials::check` | équivalent prouvé | 18 | appel au fournisseur (adresses fixes, HTTPS) non rejoué au banc : chaque vérification du banc échoue avant le réseau ; chemin réseau essayé en C contre un faux fournisseur local (test_dns) ; autorités du système (OpenSSL) au lieu de webpki |
| `GET /api/v1/bases/{mp}/public-casters` | `public_casters::for_base` | équivalent prouvé | 6 |  |
| `GET /api/v1/public-casters/{id}/members` | `public_casters::list_members` | équivalent prouvé | 11 | Query en deny_unknown_fields (clé inconnue refusée, chemin = la clé) |
| `POST /api/v1/public-casters/{id}/members` | `public_casters::members` | équivalent prouvé | 16 |  |
| `GET /api/v1/host` | `host::get` | équivalent prouvé | 13 | suggestions et constats repris (arrondis {:.0} et {:.1} par printf, même arrondi exact) ; dates de sauvegarde lues comme parse_from_rfc3339 de chrono 0.4.45 (strict) |
| `GET /api/v1/host/resources` | `resources::get` | équivalent prouvé | 6 |  |
| `POST /api/v1/host/resources` | `resources::save` | équivalent prouvé | 22 |  |
| `POST /api/v1/host/resources/apply` | `resources::apply` | équivalent prouvé | 13 | contrôleur local : faux contrôleur du banc (socket Unix privée), demandes comparées |
| `POST /api/v1/host/resources/reconcile` | `resources::reconcile` | équivalent prouvé | 8 |  |
| `POST /api/v1/host/storage` | `storage::action` | équivalent prouvé | 14 |  |
| `GET /api/v1/host/redundancy` | `host::redundancy` | équivalent prouvé | 16 | rapport privé lu comme le Rust (openat sans lien symbolique, 0600, même utilisateur, 16 Kio, inchangé pendant la lecture) ; Status écrit dans l'ordre de la structure |
| `GET /api/v1/host/redundancy/control` | `failover::status` | équivalent prouvé | 4 |  |
| `POST /api/v1/host/redundancy/control` | `failover::action` | équivalent prouvé | 7 |  |
| `GET /api/v1/host/history` | `host::history` | équivalent prouvé | 9 | hours=NaN : 500 des deux côtés (make_interval) |
| `POST /api/v1/host/report` | `host::report` | équivalent prouvé | 19 |  |
| `POST /api/v1/host/security-event` | `host::security_event` | équivalent prouvé | 12 | adresse lue par inet_pton (mêmes refus que IpAddr::from_str sur les caractères permis) |
| `POST /api/v1/host/request` | `host::request` | équivalent prouvé | 9 |  |
| `DELETE /api/v1/host/request` | `host::cancel_request` | équivalent prouvé | 2 |  |
| `POST /api/v1/rover-messages` | `rover_events::operator_message` | équivalent prouvé | 15 | cibles : bases servies (rover_watch), zone (bases publiques, haversine du port C), tous ; emit en transaction par appareil |
| `GET /api/v1/search` | `search::search` | équivalent prouvé | 24 | droits par rôle, motif ILIKE littéral, type de message RTCM (u16), numéro de session (i64), sourcetable lue comme ntrip::parse_str_line, to_lowercase par towlower (C.UTF-8) |
| `GET /api/v1/rover-apps` | `rover_apps::list` | équivalent prouvé | 7 |  |
| `POST /api/v1/rover-apps` | `rover_apps::create` | équivalent prouvé | 21 | identifiant et secret tirés au hasard : masqués ; empreinte argon2 en base |
| `DELETE /api/v1/rover-apps/{id}` | `rover_apps::revoke` | équivalent prouvé | 9 | cache des appareils du Rust (forget_device) : sans objet en C (pas de cache) |
| `GET /api/v1/bases/{mp}/rinex` | `rinex_portal::get` | équivalent prouvé | 30 | lot C (rovers) : fichiers gzip comparés décompressés au banc (date de création des RINEX), compression comparée au bit près par l'oracle ; `sha256`, `bytes_gz` masqués |
| `GET /api/v1/bases/{mp}/receiver` | `receivers::base_receiver` | équivalent prouvé | 5 |  |
| `GET /api/v1/vbs` | `vbs::status` | équivalent prouvé | 13 | dossier et dates des fichiers de vbsd propres à chaque hub : masqués |
| `GET /api/v1/vbs/bases` | `vbs::bases` | équivalent prouvé | 6 |  |
| `GET /api/v1/vbs/coordinates` | `vbs::list_coordinates` | équivalent prouvé | 3 |  |
| `PUT /api/v1/vbs/coordinates` | `vbs::import_coordinates` | équivalent prouvé | 22 | octet nul : erreur obtenue de PostgreSQL (même fonction, même ligne « L ») ; nom par défaut daté à la minute : masqué |
| `DELETE /api/v1/vbs/coordinates/{mp}` | `vbs::delete_coordinates` | équivalent prouvé | 11 | fichiers du caster réécrits (scénario vbs_coordonnees) |
| `POST /api/v1/vbs/reload` | `vbs::reload` | équivalent prouvé | 14 | fichiers de vbsd comparés octet pour octet (date masquée) |
| `GET /api/v1/vbs/decide` | `vbs::decide` | équivalent prouvé | 44 | faux vbsd du banc (script qui rend une sortie au format lu par le hub) ; sortie plafonnée à 16 Mio en C |
| `GET /api/v1/vbs/coverage` | `vbs::coverage` | équivalent prouvé | 3 |  |
| `POST /api/v1/vbs/coverage/refresh` | `vbs::coverage_refresh` | équivalent prouvé | 7 | drapeau vbs_refresh : fichier `.vbs-refresh` du dossier du caster, relevé par la boucle VBS de mh-poller (lot C, scénario vbs_couverture) |
| `GET /api/v1/vbs/probes` | `vbs::probes` | équivalent prouvé | 4 |  |
| `POST /api/v1/vbs/probes` | `vbs::create_probe` | équivalent prouvé | 9 |  |
| `PATCH /api/v1/vbs/probes/{id}` | `vbs::update_probe` | équivalent prouvé | 7 |  |
| `DELETE /api/v1/vbs/probes/{id}` | `vbs::delete_probe` | équivalent prouvé | 3 |  |
| `GET /api/v1/vbs/rovers` | `vbs::rovers` | équivalent prouvé | 3 |  |
| `GET /api/v1/vbs/stats` | `vbs::stats` | équivalent prouvé | 8 |  |
| `GET /api/v1/rover/bases` | `rover::bases` | équivalent prouvé | 14 | quota par adresse (rate_limit) repris au début de chaque route des rovers |
| `GET /api/v1/rover/bases/{mp}` | `rover::base_one` | équivalent prouvé | 58 |  |
| `GET /api/v1/rover/advice` | `rover::advice_get` | équivalent prouvé | 11 | branche VBS (VBS_ENABLE=1, couverture) non rejouée au banc : le banc tourne VBS coupé |
| `POST /api/v1/rover/advice` | `rover::advice_post` | équivalent prouvé | 20 | point ou polygone GeoJSON (aire, échantillonnage sample_zone, bases utilisées, zone_split, long_baseline) |
| `POST /api/v1/rover/ws-ticket` | `rover_ws::ws_ticket` | équivalent prouvé | 27 | lot C (rovers) ; plafond de 10 000 tickets non rejoué |
| `GET /api/v1/rover/ntrip/{mount}` | `rover_ws::ws_ntrip` | équivalent prouvé | 33 | lot C (rovers) : 27 échanges NTRIP et 23 WebSocket comparés ; plafond de 200 sessions non rejoué ; voir les écarts du lot C (rovers) |
| `GET /api/v1/rover/devices` | `rover_devices::list` | équivalent prouvé | 13 | Manager : compte du hub ou application ra1 (quota de l'application, Display de f64) |
| `POST /api/v1/rover/devices` | `rover_devices::create` | équivalent prouvé | 8 | jeton rv1 et identifiants NTRIP tirés au hasard (masqués) ; plafonds par compte (50) et par application |
| `DELETE /api/v1/rover/devices/{id}` | `rover_devices::revoke` | équivalent prouvé | 4 | cache en mémoire du Rust (forget_device) : sans objet en C |
| `POST /api/v1/rover/devices/{id}/erase` | `rover_devices::erase` | équivalent prouvé | 7 | passerelle WebSocket non convertie : aucune empreinte de session de passerelle en mémoire (le Rust n'en a pas non plus sans passerelle) ; dossiers des travaux RINEX/PPK retirés |
| `GET /api/v1/rover/session` | `rover_devices::session` | équivalent prouvé | 9 | âge des corrections (real) élargi en f64 comme json!(f32) ; base servie lue par rover::public_bases |
| `GET /api/v1/rover/events` | `rover_events::events` | équivalent prouvé | 15 | curseur (409, 410), attente d'une seconde, données fusionnées dans l'événement (extend) |
| `POST /api/v1/rover/rinex` | `rover_rinex::create` | équivalent prouvé | 35 | lot C (rovers) : travaux exécutés (archive simulée), reçus et RINEX comparés, date de création masquée |
| `GET /api/v1/rover/rinex/{job}` | `rover_rinex::status` | équivalent prouvé | 12 | travaux insérés au banc, et produits par le hub (lot C, rovers) |
| `GET /api/v1/rover/rinex/{job}/files` | `rover_rinex::files` | équivalent prouvé | 4 | expires_at = fin + 24 h |
| `GET /api/v1/rover/rinex/{job}/files/{name}` | `rover_rinex::download` | équivalent prouvé | 6 | fichiers posés au banc dans HUB_ARCHIVE_DIR/_jobs |
| `GET /api/v1/service-probes` | `service_probe_api::list` | équivalent prouvé | 10 | adresse publique (service_probe::public_host) comparée sous 5 configurations |
| `POST /api/v1/service-probes` | `service_probe_api::create` | équivalent prouvé | 22 |  |
| `PATCH /api/v1/service-probes/{id}` | `service_probe_api::update` | équivalent prouvé | 16 |  |
| `DELETE /api/v1/service-probes/{id}` | `service_probe_api::remove` | équivalent prouvé | 4 |  |
| `GET /api/v1/service-probes/{id}/results` | `service_probe_api::results` | équivalent prouvé | 11 | Query i32 ajouté ; entiers de la requête : arrêt au premier débordement comme core::num (corrigé pour tous les entiers de Query) |
| `POST /api/v1/updates/releases/upload` | `updates::release_create` | équivalent prouvé | 16 | en-têtes lus comme HeaderValue::to_str + trim ; ELF ; signature Ed25519 du JSON canonique (OpenSSL, comparée à ring : compare_updates.py ; vérifiée au banc par openssl) ; fichier comparé |
| `POST /api/v1/receivers/firmwares/upload` | `receivers::firmware_upload` | équivalent prouvé | 28 | check_upload (Septentrio, Unicore : en-tête du paquet), signature |

### Étape 6

| Route | Rust | État | Scénarios | Écarts connus |
|---|---|---|---:|---|
| `GET /api/v1/watch` | `engine::watch_get` | équivalent prouvé | 4 |  |
| `PATCH /api/v1/watch` | `engine::watch_patch` | équivalent prouvé | 14 |  |
| `GET /api/v1/network` | `engine::network` | équivalent prouvé | 5 |  |
| `POST /api/v1/network/adopt` | `engine::network_adopt` | équivalent prouvé | 7 |  |
| `GET /api/v1/watch/bases` | `engine::watch_bases` | équivalent prouvé | 13 |  |
| `GET /api/v1/bases/{mp}/surveys` | `survey::list` | équivalent prouvé | 11 |  |
| `POST /api/v1/bases/{mp}/surveys` | `survey::create` | équivalent prouvé | 15 |  |
| `POST /api/v1/surveys/{id}/cancel` | `survey::cancel` | équivalent prouvé | 7 |  |
| `POST /api/v1/surveys/{id}/adopt` | `survey::adopt` | équivalent prouvé | 16 |  |
| `GET /api/v1/antex/antennas` | `survey::antennas` | équivalent prouvé | 9 | ANTEX lu une fois (OnceLock), comme le Rust ; oracle : compare_gnss.py |
| `GET /api/v1/ppp` | `engine::ppp_status` | équivalent prouvé | 5 |  |
| `PATCH /api/v1/ppp` | `engine::ppp_update_settings` | équivalent prouvé | 19 | écritures partielles avant un 400 (défaut du Rust, reproduit) |
| `GET /api/v1/ppp/bases/{mp}` | `engine::ppp_base` | équivalent prouvé | 5 |  |
| `GET /api/v1/ppp/bases/{mp}/history` | `engine::ppp_history` | équivalent prouvé | 12 | hours=NaN : 500 (défaut du Rust, reproduit) |
| `POST /api/v1/ppp/bases/{mp}/adopt` | `engine::ppp_adopt` | équivalent prouvé | 9 |  |
| `GET /api/v1/ssr` | `engine::ssr_status` | équivalent prouvé | 7 |  |
| `PATCH /api/v1/ssr` | `engine::ssr_update_config` | équivalent prouvé | 22 |  |
| `POST /api/v1/ssr/sources` | `engine::ssr_create_source` | équivalent prouvé | 17 |  |
| `POST /api/v1/ssr/sourcetable` | `engine::ssr_sourcetable` | équivalent prouvé | 44 | faux casters SSR du banc (NTRIP 1 et 2, ICY, TLS, délais) ; voir écarts TLS |
| `PATCH /api/v1/ssr/sources/{id}` | `engine::ssr_update_source` | équivalent prouvé | 18 |  |
| `DELETE /api/v1/ssr/sources/{id}` | `engine::ssr_delete_source` | équivalent prouvé | 5 |  |
| `GET /api/v1/rover/ppk/{job}` | `rover_ppk::status` | équivalent prouvé | 8 | lot C (rovers) |
| `GET /api/v1/rover/ppk/{job}/positions.csv` | `rover_ppk::positions` | équivalent prouvé | 6 | lot C (rovers) : positions.csv comparé octet pour octet |
| `POST /api/v1/rover/ppk` | `rover_ppk::create` | équivalent prouvé | 28 | lot C (rovers) : six calculs exécutés (ligne de base, ambiguïtés fixées), bilans comparés |

### Étape 7

| Route | Rust | État | Scénarios | Écarts connus |
|---|---|---|---:|---|
| `GET /api/v1/branding` | `branding::get` | équivalent prouvé | 8 | sous-titre réglé comparé (scénario branding) |
| `PUT /api/v1/branding` | `branding::put` | équivalent prouvé | 26 | axum::Json seul : rejets d'axum (415, 400, 422 en text/plain), corps lu avant le contrôle du rôle |
| `GET /api/v1/agents` | `agent::list` | équivalent prouvé | 4 |  |
| `POST /api/v1/agents` | `agent::create` | équivalent prouvé | 7 | identifiant et secret tirés au hasard : masqués |
| `DELETE /api/v1/agents/{id}` | `agent::revoke` | équivalent prouvé | 4 |  |
| `GET /api/v1/agent/brief` | `agent::brief` | équivalent prouvé | 8 | `error_reports_24h` masqué au banc (journal des avertissements de chaque hub : textes des erreurs de reqwest et sqlx non reproduits) |
| `GET /api/v1/fleet/agents` | `agent::fleet_agents` | équivalent prouvé | 8 | cache de 30 s partagé par fichier |
| `GET /api/v1/agent/proposals` | `agent::proposals` | équivalent prouvé | 8 | jeton ai1 vérifié (argon2) à chaque requête : le Rust garde 60 s un jeton vérifié (compte désactivé ou échu pendant ces 60 s : accepté par le Rust, refusé par le C) |
| `POST /api/v1/agent/proposals` | `agent::propose` | équivalent prouvé | 20 | jeton ai1 vérifié (argon2) à chaque requête : le Rust garde 60 s un jeton vérifié (compte désactivé ou échu pendant ces 60 s : accepté par le Rust, refusé par le C) |
| `POST /api/v1/agent/proposals/{id}/approve` | `agent::approve` | équivalent prouvé | 12 | exécution (état d'une base, message, PPP, acquittement) au nom de l'opérateur ; échec consigné avec le texte de l'erreur |
| `POST /api/v1/agent/proposals/{id}/reject` | `agent::reject` | équivalent prouvé | 2 |  |
| `GET /api/v1/ai/budget` | `agent::ai_budget` | équivalent prouvé | 3 |  |
| `PATCH /api/v1/ai/budget` | `agent::ai_set_budget` | équivalent prouvé | 6 |  |
| `POST /api/v1/ai/ask` | `agent::ai_ask` | équivalent prouvé | 23 | faux serveur de l'API Messages (`ia_demander`, `ia_injoignable`) ; voir « Lot C : Demander à l’assistant IA » |
| `GET /api/v1/ai/requests` | `agent::ai_requests` | équivalent prouvé | 2 |  |
| `GET /` | `core::index` | équivalent prouvé | 2 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet |
| `GET /rover` | `core::rover_page` | équivalent prouvé | 1 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet |
| `GET /rover-app.js` | `core::rover_app` | équivalent prouvé | 1 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet |
| `GET /rover-links.js` | `core::rover_links` | équivalent prouvé | 1 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet |
| `GET /rover.webmanifest` | `core::rover_manifest` | équivalent prouvé | 1 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet |
| `GET /rover-icon.svg` | `core::rover_icon` | équivalent prouvé | 1 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet |
| `GET /rover-sw.js` | `core::rover_sw` | équivalent prouvé | 2 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet |
| `GET /i18n/{name}` | `core::i18n` | équivalent prouvé | 7 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet ; nom en UTF-8 invalide : 400 comparé |
| `GET /charte.css` | `core::charte` | équivalent prouvé | 2 | fichier lu au démarrage (MH_CHARTE_CSS) |
| `GET /vendor/leaflet/{*name}` | `core::vendor_leaflet` | équivalent prouvé | 14 | fichier lu au démarrage (MH_STATIC_DIR, C23 sans #embed), octet pour octet (images comprises) ; %2F décodé comme axum |
| `GET /aide` | `help::aide` | équivalent prouvé | 4 | manuel lu au démarrage (`MH_MANUEL_DIR`, C23 sans #embed) et rendu une fois (`src/markdown.c`, portage de pulldown-cmark 0.12.2) ; gabarit de help.rs (`PAGE_HELP_*`), octet pour octet |
| `GET /help` | `help::help` | équivalent prouvé | 4 | idem (manuel anglais) |
| `GET /vie-privee` | `privacy::page` | équivalent prouvé | 5 | gabarit repris du Rust par tools/pages_rust.py (make pages-check) ; variables d'environnement lues à chaque requête comme le Rust |

## Corrections de l'audit de sécurité de décembre 2026 (P-01 à P-12)

Défauts listés par `docs/securite/audit-hub-c-2026-12.md` (§ 5, PR #67), corrigés un sujet par PR.
Chaque correction a un essai qui échoue sur le `main` d'avant et passe après.

### P-01 : tête des réponses bornée dans les clients HTTP sortants

Les trois clients HTTP de libevent du hub (`mapi.c` : API du caster, appelée aussi par
`GET /health` sans compte ; `notify.c` : webhooks, Telegram, « Demander à l’assistant IA » ; `dns.c` :
vérification DNS) bornaient le corps des réponses, jamais leur tête : un serveur hostile qui
envoie des en-têtes sans fin, ou une ligne d'en-tête sans fin, faisait grossir le hub jusqu'à son
arrêt. La tête (ligne d'état et en-têtes) est maintenant bornée à `MH_HTTPC_MAX_HEAD`
(8 Kio + 100 × 4 Kio, `src/http.h`), le même plafond que le client hyper de reqwest dans le Rust :
au-delà, la requête échoue comme une erreur de transport. **Pas d'écart avec le Rust** : une tête
légitime de 300 Kio reste acceptée des deux côtés.

Les autres clients sortants, écrits à la main, étaient déjà bornés : NTRIP (`ntrip.c`, lignes de
8 Kio, lues une à une), sourcetable (`sourcetable.c`, lignes de 8 Kio), MCP (`mcp_http.c`, même
plafond que hyper), `mh-host` (`host_main.c`, tête de 64 Kio), SMTP (`mail.c`, réponse de
100 000 octets).

Preuve : `tests/test_clients_http.c` (`make check`, `make valgrind`) : faux serveur local qui
répond « 200 » puis 64 Mio d'en-têtes (lignes de 1 Kio, ou une seule ligne sans fin) aux trois
clients. Sur le `main` d'avant : 6 échecs, chaque client lit les 64 Mio ; après : chaque client
abandonne après moins de 5 Mio envoyés (le reste n'est que dans les tampons des sockets), et la
tête légitime de 300 Kio passe.

### P-02 : pages statiques servies sans copie (client qui ne lit pas sa réponse)

Le hub garde la réponse d'une connexion jusqu'à ce que le client la lise. Pour la page d'accueil
(`GET /`, 607 Kio) et les autres fichiers lus au démarrage (`routes_static.c` : pages, Leaflet,
carte VBS), chaque connexion gardait une **copie entière** : 300 connexions sans compte qui ne
lisent pas = 214 Mio de plus (mesuré), au-delà du plafond de 1 Go du conteneur vers 1 500
connexions. Le Rust sert ces fichiers depuis le programme, sans copie (+5 Mio).

Correction : un corps **prêté** (`mh_resp_static`, champ `body_ref` de `mh_resp`) pour ces
fichiers, qui vivent jusqu'à l'arrêt du hub ; le fil réseau l'ajoute au tampon de sortie par
référence (`evbuffer_add_reference`), en clair comme en TLS. Une connexion qui ne lit pas ne
garde plus que la tête de la réponse. Octets envoyés inchangés (GET, HEAD, TLS) : **pas d'écart
avec le Rust**.

Reste, comme dans le Rust : une réponse calculée (JSON…) est gardée en entier tant que le client
ne la lit pas (hyper garde de même son `Bytes`), au plus une par connexion (la suivante n'est lue
qu'après), 4 096 connexions au plus, fermées après 300 s sans progrès.

Preuves : `tools/essai_contre_pression.py` (`make essai-contre-pression`, banc prêt) : 300
connexions `GET /` qui ne lisent pas. `main` d'avant : **+213,7 Mio, échec** (seuil : le quart d'une
copie par connexion, 44 Mio) ; après : +1,6 Mio (2 000 connexions : +11 Mio) ; hub Rust : +4,8 Mio ;
page identique après, en clair et en TLS, HEAD sans corps. `tests/test_socle.c` (`corps_prete`) :
mêmes octets qu'une réponse copiée, HEAD sans référence, corps prêté oublié si la réponse est
réécrite.

### P-04 et P-05 : lecture hors tampon (portail RINEX) et adresse illisible (arrêt du hub)

- **P-04** (`routes_rinex_portal.c`) : un nom de système copié par `strndup` (qui s'arrête au
  premier octet nul) était relu avec sa longueur d'origine : avec
  `systems=%00AAAA…`, lecture hors tampon (ASan : `heap-buffer-overflow`, hub arrêté ; sans ASan,
  jusqu'à 400 Kio lus hors tampon), compte propriétaire d'une base. La tranche est maintenant
  copiée en entier, octets nuls compris : le nom est refusé (400 « système inconnu ») et le
  message garde l'octet nul comme le Rust (`mh_api_error_n` : message de longueur donnée,
  `\u0000` en JSON, que `json_string` coupait).
- **P-05** : `evhttp_uri_free` n'accepte pas un pointeur nul. Une adresse que libevent ne sait
  pas lire arrêtait le hub : `ANTHROPIC_API_URL` (« Demander à l’assistant IA », `routes_agent.c`), mais
  aussi, trouvé en corrigeant, les envois de `notify.c` (webhooks, Telegram) et la vérification
  DNS (`dns.c`). Les quatre appels sont gardés.

Preuves : scénario `rinex_portail` du banc (2 requêtes ajoutées, octet nul en tête et au milieu du
nom) : `main` d'avant : hub C arrêté par ASan à la première ; après : 37 réponses sur 37
identiques au Rust. `tests/test_clients_http.c` (`adresses_illisibles`) : `main` d'avant : SEGV
dans `evhttp_uri_free` (`dns.c`) ; après : l'appel échoue proprement. Hub lancé avec
`ANTHROPIC_API_URL='http://127.0.0.1:1/ {x}'`, puis `POST /api/v1/ai/ask` : `main` d'avant : hub
arrêté (SEGV) ; après : 500 « erreur interne », comme le Rust.

### P-11 et P-12 : descripteurs de fichiers (héritage, épuisement)

- **P-11** : les programmes lancés par le hub (`vbsd` par `vbs.c`, `smartctl` par
  `storage_inventory.c` dans `mh-host`, `mh-poller` par `main.c`) héritaient des sockets du hub :
  écoutes, connexions des clients, tubes des autres lancements en cours. Correction : écoutes
  ouvertes avec `LEV_OPT_CLOSE_ON_EXEC` (libevent accepte alors avec `SOCK_CLOEXEC`), et
  `posix_spawn_file_actions_addclosefrom_np(…, 3)` aux trois lancements (glibc ≥ 2.34, Ubuntu
  24.04 : 2.39) : le programme lancé ne garde que l'entrée et les sorties standard.
- **P-12** : quand `accept` échoue (descripteurs épuisés), libevent rappelait l'écoute aussitôt,
  sans fin : 108 Mo de journal et un cœur plein en 3 s (limite de 64 descripteurs, 100
  connexions). Correction : `evconnlistener_set_error_cb` : une ligne de journal par seconde au
  plus, écoutes suspendues 1 s puis rouvertes (comme hyper dans le Rust).

Pas d'écart de réponses avec le Rust. Preuves : `tools/essai_descripteurs.py`
(`make essai-descripteurs`, banc prêt) : faux `vbsd` qui relève ses descripteurs pendant
`GET /api/v1/vbs/decide` avec 5 clients connectés ; hub limité à 64 descripteurs, 100
connexions pendant 3 s. `main` d'avant : **3 échecs** (7 sockets héritées ; 108 697 064 octets de
journal ; 2,98 s de calcul) ; après : 0 socket, 261 octets de journal, 0,00 s, sert de nouveau
après ; hub Rust : 0 socket, 551 octets, 0,30 s. Même résultat sous ASan et UBSan.

### P-09 : variable d'identifiants d'une source SSR limitée à `SSR_AUTH_…` (hub C et hub Rust)

`auth_env` d'une source SSR nomme la variable d'environnement qui donne « utilisateur:mot de
passe ». Tout nom était admis : un opérateur pouvait nommer `DATABASE_URL`, `JWT_SECRET`…,
apprendre si elle existe (`auth_present`), et le service `gnss-ssr` aurait envoyé sa valeur (si
elle contient « : ») à l'hôte de la source, choisi par l'opérateur. Défaut **commun aux deux hubs**
(le Rust est en service) : corrigé des deux côtés, de la même façon, sans fonction nouvelle
pour l'utilisateur (côté Rust, seulement deux petites fonctions internes de contrôle :
`ssr::auth_env_name_ok`, `SsrSource::auth_var`).

- Enregistrement (`POST` et `PATCH /api/v1/ssr/sources`) : vide, ou `SSR_AUTH_` suivi de lettres,
  chiffres, « _ » ; sinon 400 « auth_env doit être un nom de variable d'environnement commençant
  par SSR_AUTH_ … ». C'est la convention déjà annoncée (exemple de la page « SSR_AUTH_IGS »,
  `docker-compose.yml`).
- Emploi (Rust `ssr.rs` : connexion de `gnss-ssr`, compte effectif, `auth_present` ; C
  `routes_ssr.c` : `auth_present`, comptes réservés) : une **ancienne ligne** qui nomme une autre
  variable n'est jamais lue (`auth_present` faux, aucune connexion avec ces identifiants, une ligne
  d'avertissement du service).
- Page : contrôle local aligné (`ENV_RE`).

À faire par l'exploitant : une source qui nommait une variable hors de `SSR_AUTH_…` doit être
renommée (variable et source), sinon elle se connecte sans identifiants.

Preuves : scénario `moteur_ssr` du banc (3 requêtes ajoutées : `DATABASE_URL`, variable présente
hors du préfixe, préfixe seul ; une ancienne ligne hors du préfixe avec sa variable présente ;
variables d'essai renommées `SSR_COMPTE_CLUB` → `SSR_AUTH_CLUB`, `SSR_COMPTE_LIBRE` →
`SSR_AUTH_LIBRE`, `SSR_SANS_DEUX_POINTS` → `SSR_AUTH_SANS_DEUX_POINTS`, mêmes vérifications).
Hubs d'avant la correction : les trois requêtes ajoutées sont acceptées par les deux hubs
(`DATABASE_URL` : 200, attendu 400 ; les deux autres : 409, attendu 400). Après : 79/79
réponses identiques, base identique. Rust : essai `variable_d_identifiants_prefixee`
(`ssr.rs`), `cargo test -p rtkc-hub` complet, clippy et fmt propres. Traduction anglaise du
message de la page mise à jour (`i18n/en.json`).

### P-10 : rôle vérifié avant la lecture du corps des dépôts (hub C et hub Rust)

Sur les deux routes de dépôt volumineux (`POST /api/v1/updates/releases/upload`, 256 Mio au plus ;
`POST /api/v1/receivers/firmwares/upload`, 128 Mio au plus), les deux hubs vérifiaient le compte,
puis lisaient tout le corps, et seulement ensuite le rôle (administrateur). Tout compte, même
simple lecteur, faisait donc lire et garder en mémoire jusqu'à 256 Mio par connexion. Défaut
**commun aux deux hubs** (le Rust est en service) : corrigé des deux côtés, de la même façon.

- Ordre, dans les deux hubs : compte, **rôle** (et, pour les firmwares, fonction ouverte par
  `HUB_RECEIVER_FIRMWARE`), **puis** lecture du corps, puis double authentification (inchangée :
  elle reste après le corps, comme avant, pour ne pas vérifier deux fois un code à usage unique
  dans le C, qui rappelle le gestionnaire une fois le corps lu).
- C : `mh_require` (et `require_enabled`) placés avant `mh_body_deferred` dans
  `routes_updates.c` et `routes_receivers.c`.
- Rust : les deux gestionnaires prennent la requête (`axum::extract::Request`) au lieu du corps
  déjà lu, vérifient le rôle, puis lisent le corps (`Bytes::from_request`, mêmes limites
  `DefaultBodyLimit` et `RequestBodyLimitLayer`, même réponse 413 au-delà). Aucune fonction
  nouvelle ; le reste du gestionnaire est inchangé (seulement mis dans un bloc `async`).

Réponses inchangées : un corps annoncé au-delà de la limite reste refusé d'emblée par 413 (la
longueur annoncée est contrôlée avant le gestionnaire, dans les deux hubs) ; un compte sans le
rôle reçoit 403, comme avant, mais sans que le corps soit lu.

Preuves : `tools/essai_depot_role.py` (`make essai-depot-role ESSAI_RUST=1`) : un lecteur annonce
120 Mio sur chaque route et les envoie. Avant : les deux hubs lisent les 120 Mio puis répondent
403 (4 échecs). Après : 403 après 2,6 Mio envoyés (les tampons des sockets locales), dans les deux
hubs ; un corps annoncé de 300 Mio : 413 dans les deux hubs, avant et après (12/12). Banc : `corps_requetes`, `firmwares`, `firmwares_fermes`, `mises_a_jour`, `socle` :
296/296 réponses identiques, bases identiques.

### P-03 : contre-pression de la passerelle WebSocket des rovers

La passerelle (`GET /api/v1/rover/ntrip/{montage}`, ouverte sans compte par un ticket public)
recopiait le flux du caster vers le rover sans regarder ce qui attendait déjà l'envoi. Un rover qui
ne lit plus faisait garder au hub tout le flux du caster (jusqu'à 200 sessions). Le Rust attend que
chaque trame parte (`ws.send(…).await`) avant de relire le caster : il n'a pas ce défaut.

Correction (`rover_ws.c`, C seul) : au-delà de 256 Kio en attente vers le rover, la lecture du
caster est suspendue, et l'attente de 30 s du silence du caster aussi (le Rust, bloqué dans
l'envoi, ne la compte pas non plus) ; quand le rover a tout reçu, la lecture reprend avec ce qui
attendait. Si le caster ferme pendant la pause, les trames restantes sont relayées d'abord, puis
la fermeture (« caster_closed »), comme le Rust.

Preuves : `tools/essai_passerelle_ws.py` (`make essai-passerelle-ws ESSAI_RUST=1`) : faux caster
local qui envoie des trames RTCM sans fin, 10 rovers qui ne lisent pas pendant 6 s. Avant : le
hub C lit 105 Mio par session et grossit de 1 029 Mio ; Rust : 5,4 Mio par session, +1,7 Mio.
Après : C 4,8 Mio par session, +2,7 Mio ; un rover qui lit reçoit toujours des trames RTCM
entières, avant et après les rovers bloqués. Banc : `inspection`, `rovers_passerelle` : 145/145
réponses identiques, bases identiques.

### P-07 : appels sortants qui gelaient le hub (`/health`, résolution du caster)

- **`GET /health`** (sans compte) appelait l'API d'administration du caster dans un fil de
  travail, avec 10 s de délai : un caster muet et 8 requêtes suffisaient à rendre le hub muet
  10 s. L'appel se fait maintenant dans un travail détaché (`fond.c`, attendu à l'arrêt du hub) ;
  les requêtes attendent son résultat sans fil de travail (`mh_ctx_wait`, comme le Rust qui
  attend sans bloquer). Une seule sonde à la fois : les requêtes qui arrivent pendant une sonde
  prennent son résultat. Réponse inchangée (`caster` vrai ou faux, même délai de 10 s).
- **Passerelle WebSocket des rovers** : le nom du caster était résolu (`getaddrinfo`) dans le fil
  réseau, qui sert toutes les connexions : une résolution lente gelait tout le hub. Elle se fait
  maintenant dans un fil détaché, comme le Rust (`TcpStream::connect`), et le résultat revient
  dans la boucle par un événement. Un rover qui part pendant la résolution, ou l'arrêt du hub,
  détachent la demande sans attendre (le fil libère ce qui reste).

Reste, connu : les autres appels au caster (routes avec compte : bases, sessions, montages…) se
font toujours dans les fils de travail, comme avant ; ils demandent un compte. Un caster muet
pendant qu'un exploitant travaille ralentit donc encore ces routes, pas `/health` ni les
connexions sans compte.

Preuves : `tools/essai_appels_sortants.py` (`make essai-appels-sortants ESSAI_RUST=1`) :
1. caster d'administration muet, 16 `GET /health` simultanés, puis une requête simple : avant,
   19,5 s (hub C) ; après, 0,00 s ; Rust 0,01 s ; les 16 réponses gardent « caster : false » ;
2. résolution de « caster-lent » ralentie à 5 s par `tools/getaddrinfo_lent.c` (LD_PRELOAD, sans
   réseau) : une requête simple pendant la résolution prend 4,51 s avant, 0,00 s après (Rust :
   0,00 s) ; la session reçoit ensuite le flux RTCM ; rover parti pendant la résolution et arrêt
   du hub pendant une résolution : arrêt propre sous ASan et UBSan.
Banc : `caster`, `caster_absent`, `caster_illisible`, `inspection`, `rovers_passerelle`,
`sante`, `socle` : 233/233 réponses identiques, bases identiques.

### P-06 et P-08 : fichiers d'échange du hub hors du dossier du caster

Le hub C a plusieurs programmes (`mh-backoffice`, `mh-poller`, `mh-hubctl`) qui partagent un
peu d'état par des fichiers ; le Rust, en un seul processus, le garde en mémoire. Ces fichiers
étaient dans le dossier de configuration du caster (`CASTER_CONFIG_DIR`), que le conteneur du
caster écrit sous le même compte :

- **P-06** : verrou `.sync.lock` pris par `fcntl(F_SETLKW)` sans délai. Un autre processus qui
  gardait un verrou de lecture dessus bloquait tous les fils de travail : hub muet.
- **P-08** : `.fleet-cache.json` (cache de l'agent réseau) écrit en 0644 et relu sans contrôle :
  un contenu forgé était servi à l'équipe (`GET /api/v1/fleet/agents`) et au contexte de l'agent
  IA (`GET /api/v1/agent/brief`, consignes injectées). Même famille : `.reload-pending`,
  `.vbs-refresh`, et la table de la passerelle des rovers (`_jobs/.passerelle-ws`).

Correction (`prive.c`, nouveau, C seul) :
- tous ces fichiers sont dans le **dossier privé du hub** : `$MH_RUN_DIR` s'il est donné, sinon
  `<HUB_ARCHIVE_DIR>/_jobs/.prive` (créé en 0700 ; les identifiants de travaux sont
  alphanumériques, un nom qui commence par un point n'en est jamais un). Le dossier doit être un
  vrai dossier (pas un lien), au compte du hub, écrit ni par le groupe ni par les autres ; sinon
  les fichiers d'échange sont refusés (une ligne d'avertissement) ;
- lecture : ouverture sans suivre de lien, fichier ordinaire au compte du hub, taille bornée
  (16 Mio pour le cache, 4 Mio pour la table de la passerelle) ; drapeaux de présence crus
  seulement s'ils sont des fichiers ordinaires du hub ;
- écriture : fichier temporaire exclusif (0600, sans suivre de lien) puis renommage ;
- verrou : attendu 10 s au plus (`F_SETLK` répété), puis la synchronisation continue sous le
  seul verrou de fil, comme avant quand le verrou ne pouvait pas être pris (écritures par
  renommage).

Les anciens fichiers du dossier du caster ne sont plus lus ; ils peuvent être effacés.

**À décider par le propriétaire** (déploiement du hub C, pas encore écrit) : donner à
`MH_RUN_DIR` un dossier propre au conteneur du hub (par exemple un `tmpfs` en 0700), plutôt que
le défaut dans `HUB_ARCHIVE_DIR`, que d'autres services peuvent monter.

Preuves : `tools/essai_fichiers_partages.py` (`make essai-fichiers-partages ESSAI_RUST=1`) joue le
conteneur du caster (accès au seul `CASTER_CONFIG_DIR`). Avant : la consigne forgée de
`.fleet-cache.json` sort par `/api/v1/fleet/agents` et `/api/v1/agent/brief` ; avec un verrou de
lecture sur `.sync.lock`, 8 `POST /api/v1/caster/reload` ne répondent pas en 40 s, et une requête
simple non plus (hub muet). Rust : rien de tout cela. Après : consigne absente, 8 réponses en
0,1 s, requête simple en 0,00 s (aussi sous ASan et UBSan). Essais unitaires (`test_poller.c`,
`dossier_prive`) : dossier écrit par d'autres ou lien refusés, fichier lien ou trop gros refusé,
écriture à travers un lien sans toucher sa cible. Banc complet : voir la PR.

