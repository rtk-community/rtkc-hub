# API du back-office (`/api/v1`)

Authentification : `POST /api/v1/auth/login` → `{"token": …}`, puis `Authorization: Bearer <token>`
(12 h). WebSocket : `?token=` dans l'URL. Erreurs : statut HTTP + `{"error": "…"}`.
Actions critiques (comptes, comptes et réglages de l'IA, clés, versions et plans de mise à jour, firmware
des récepteurs, sauvegardes, stockage, bascule, DNS, réglages du caster, réseau Decipede) : plus de code redemandé geste par geste (décision du
propriétaire, 11/11/2026), la session ouverte à la connexion suffit ; avec `HUB_MFA=required`,
`403 mfa_enrolment_required` pour un compte sans double authentification activée (avec le réglage
« Comptes sans 2e facteur » de la page Caster : pour les administrateurs seulement). Rien n'est demandé
pour le travail courant.
Rôles croissants : `viewer` < `owner` < `operator` < `admin`.

| Méthode et chemin | Rôle minimal | Description |
| --- | --- | --- |
| `POST /auth/login` `{username, password, totp?}` | public | jeton JWT ; compte à double authentification sans `totp` : `401 totp_required` |
| `GET /auth/totp` · `POST /auth/totp/setup` `{password}` · `POST /auth/totp/enable` `{code}` · `POST /auth/totp/disable` `{password, code}` · `POST /auth/totp/recovery` `{password, code}` | viewer (son compte) | double authentification : état, QR code et adresse `otpauth://`, activation (rend 10 codes de secours une fois), désactivation, nouveaux codes |
| `POST /users/{id}/totp/reset` | admin | retire la double authentification d'un compte |
| `GET /me` · `POST /me/password` | viewer | profil (`decipede` présent si la page Decipede est proposée, contrat 16), changement de mot de passe |
| `GET /users` · `POST /users` · `PATCH /users/{id}` · `DELETE /users/{id}` | admin | comptes |
| `GET /overview` | viewer | compteurs : bases, QC, sessions, alertes, trafic 24 h |
| `GET /bases?origin&state&q&qc&bench&limit&offset` | viewer (owner : les siennes) | liste paginée |
| `POST /bases` | operator | base `local` (identifiants NTRIP rendus une fois) ou `remote` (caster externe) |
| `GET /bases/{mp}` | viewer | fiche, dernier QC, clients, alertes ouvertes |
| `GET`, `PUT /bases-recording` | viewer, admin | enregistrement des mesures des bases : `enabled`, `days`, `kept_days` (ménage, aussi à l'arrêt), `origin`, `stopped_bases`, `surveys_running`, `usage` (place par base, `survey_bytes` des levés compris) ; `PUT {"enabled", "days"?, "erase_older"?}` (1 à 3650) l'emporte sur `HUB_ARCHIVE_DAYS`, pris en compte en 30 s ; une durée plus courte qui efface des jours déjà gardés demande `"erase_older": true`, sinon `409 confirmation_required` et rien ne change ; le même document accompagne `GET /conservation?recording=true` (`bases_recording`) |
| `POST /bases-recording/erase` | admin | efface les mesures gardées, celles des levés finis et les fichiers préparés pour les rovers : `{"mountpoint"}` ou `{"all": true}` → `erased_bytes`, `jobs_expired`, `surveys_kept` (levés en cours) ; `409` pendant qu'un calcul les lit |
| `GET`, `PUT /bases/{mp}/recording` | viewer (owner : ses bases), admin | base arrêtée ou non (`enabled`), place par jour (`days`) ; arrêtée : ni enregistrée ni remise |
| `PATCH /bases/{mp}` | owner/operator | métadonnées ; operator : QC, banc, propriétaire, référence, VPN obligatoire, accès remote |
| `GET /bases/{mp}/sky?hours=` | viewer (owner : ses bases) | ciel et signaux : dernier instantané (`sats` : azimut, élévation, C/N0 médian par signal, pertes de verrouillage ; `suite` : séquence de messages par époque, cadence, gigue, intervalle par type) et série par tranche (satellites, C/N0 moyen, pertes, cadence) |
| `GET /bases/{mp}/rinex?from_utc=&to_utc=&interval_s=&systems=&kind=` | operator (owner : ses bases) | portail RINEX : 24 h au plus depuis l'archive RTCM du hub, décimées (`interval_s`, 30 s par défaut ; 14 400 époques au plus, soit 4 h à 1 s ou 24 h à 6 s) et réduites aux systèmes (`GPS,GAL,GLO,BDS,QZS`) ; `kind=receipt` (défaut) : reçu (époques, couverture, trous, coordonnée diffusée, empreintes, noms longs IGS des fichiers) et conformité au format (`conformity` : verdict, erreurs, remarques, satellites, sauts) ; `kind=obs` ou `nav` : le fichier en gzip ; `format=crx` : observations en Hatanaka (`…_MO.crx.gz`, `gnss_engine::crinex`). Produit gardé 10 min |
| `GET /stats/rtcm` | staff | analyse globale des flux : C/N0 par tranche d'élévation et constellation, satellites par base, suites de messages, cadences, types et signaux (dernière minute de chaque base suivie) |
| `GET /host/technical-report` | admin humain | [Rapport technique](hub-c/rapport-technique.md), texte UTF-8 français de 64 Kio au plus, sans cache. 409 si un autre rapport est en cours. |
| `GET /host` · `GET /host/history?hours=` | staff | serveur : dernier relevé (processeur, température, mémoire, swap, disque, réseau, bridage, conteneurs, interfaces, disques), inventaire, mises à jour disponibles, demande en cours, dernière action, taille de la base, suggestions d'optimisation ; historique par tranche. Avec `GET /host?detail=c`, le champ `code` identifie chaque conseil connu, indépendamment du titre. Un code absent ou inconnu laisse le titre et le détail utilisables ; hub C : `background_tasks{ok, last_sign_at, stops}`, tâches de fond du hub, dernier signe de vie et arrêts depuis le démarrage. |
| `POST /host/report` | jeton `X-Host-Token` (agent hub-host) | relevé de l'agent ; rend la demande d'action en attente (une seule fois) |
| `POST /host/request {"action"}` · `DELETE /host/request` | admin | demande exécutée par l'hôte : `upgrade` (apt), `hub-update` (deploy/update.sh), `prune` (Docker, journaux), `reboot` ; annulation ; hub C : 409 pendant une mise à jour du hub (`DELETE` reste permis si une autre action attend) ; `remplace`, avec `hub-update` : action en attente dont la mise à jour a pris la place ; quand elle est demandée et attend la machine, 409 pour `upgrade`, `prune` et `reboot` (l'annuler d'abord) |
| `GET /host/release` | compte connecté | hub C seul ; version publiée du hub : `{state, reason, checked_at, tried_at, last_ok, unfinished, installed_tag, installed_suspended, hidden_candidates, version, manual, banner, search{state, at}, candidates}`. `manual` : correction grave qui manque à un hub au code modifié sur place, à reprendre à la main (`banner.manual` vaut alors `true`). `state` : `disponible`, `a_jour`, `non_annoncee`, `aucune_publiee`, `aucune_proposee`, `divergente` ou `non_verifiable` (raison dans `reason`). `banner` rempli pour l'administrateur seulement ; un propriétaire reçoit `{"banner": null}` |
| `POST /host/release/search` · `PUT /host/release {"candidates"}` | admin | hub C seul ; demande à la machine d'interroger le dépôt, sans rien installer (409 si une autre demande attend) ; proposer aussi les versions candidates, éteint d'origine, journalisé. Installation de la version montrée : `POST /host/request {"action": "hub-update@vX.Y.Z"}` (409 si ce hub ne la propose pas) |
| `GET /host/update-progress` | admin | hub C seul ; mise à jour du hub en cours ou dernière faite : `{etat, etape, cause, debut, fin, duree_s, duree_precedente_s, limite_s, action, rev, caster, images, silence_s, sans_avance_s, demande}`. `etat` : `en_cours`, `sans_nouvelles` (plus de signe de vie depuis 2 min), `interrompue`, `reussie`, `deja_a_jour`, `echec`, `illisible` ou `aucun`. `images` : `{nom: ["assemblage" ou "compilation", fait, total]}`. `demande` : mise à jour demandée que la machine n'a pas encore prise. Pendant `en_cours`, `POST /host/request`, `DELETE /host/request` (sauf si une autre action attend) et `POST /host/storage` (`apply`) répondent 409 ; tant que `demande` est remplie, seulement `POST /host/storage` (`apply`) et `POST /host/request` autre que `hub-update` |
| `GET /watch` · `PATCH /watch` | staff / operator | surveillance automatique : `config` `{enabled, move_warn_m, move_crit_m, sustain_min, auto_degrade, auto_quarantine, auto_restore, notify_owner, auto_correct, correct_after_h}` et compte des verdicts |
| `GET /watch/bases?verdict=` | viewer (owner : ses bases) | diagnostic par base : `verdict` (ok, moved, network, equipment, silent, unknown ; hub C, réglage allumé : uncertain), `confidence`, `summary`, `evidence`, `last_action` ; aussi dans `GET /bases/{mp}` (`watch`) |
| `GET /watch/uncertainty` · `PUT /watch/uncertainty` | staff / admin | hub C seul (le Rust répond 404) ; réglage « ne peut pas juger » de la surveillance, éteint par défaut : `{enabled, origin, default_enabled, setting_unreadable, min_solutions, min_share}` ; `PUT {enabled}` journalisé (`watch_uncertainty_on`, `watch_uncertainty_off`). Allumé, un diagnostic « ok » que trop peu de positions appuient devient `uncertain`, confiance 0, raison dans `summary` (`docs/hub-c/surveillance-incertaine.md`) |
| `GET /alert-thresholds` | staff | hub C seul ; seuils d'alerte réglés par l'environnement et valeurs fixes, lecture seule : `{items: [{group, id, variable, unit, default, value, state, min?, max?}]}`, `state` : `default`, `set`, `clamped`, `unreadable` ou `fixed` (`docs/hub-c/alertes-escalade.md`) |
| `GET /alert-escalation` · `PUT /alert-escalation` | staff / admin | hub C seul ; prévenir une deuxième personne d'une alerte restée sans réponse, éteint par défaut : `PUT {enabled, delay_min, critical_only, email, webhook}` (délai de 5 à 1440 minutes) journalisé ; les adresses ne sont rendues qu'à un administrateur (`docs/hub-c/alertes-escalade.md`) |
| `GET /ia-interne/a-faire` | compte connecté (propriétaire : ses bases) ; jamais un compte IA | hub C seul ; alertes ouvertes rangées en dossiers, en codes et en nombres, calculées à la demande, rien gardé : `{calcule_le, suivies, mes_bases, alertes, dossiers_ouverts, a_voir, vus_en_cours, peut_acquitter, escalade, fiches, dossiers, autres, proches, revenus, n_revenus, rien, n_rien, sans_alerte, pas_vu}` ; chaque dossier dit sa `cause` (`{cause, certitude, precision, preuves, manque}`), `vu_par` et `vu_s`, chaque alerte `deuxieme` (message à la deuxième personne : parti, prévu, ou `null`) (`docs/hub-c/ia-interne.md`) |
| `GET /ia-interne/causes[?mountpoint=]` | compte connecté (propriétaire : ses bases ; 404 pour une autre) ; jamais un compte IA | hub C seul ; la cause de chaque base en panne, ou l'état d'une base et ses causes : `{calcule_le, items: [{mountpoint, constat, trajet, valable_s, causes}]}` ; les mêmes causes que `a-faire` et que le champ `causes` des bases de `GET /agent/brief` (`docs/hub-c/ia-interne.md`) |
| `GET /quality-reports?day=` · `PUT /quality-reports` · `GET /quality-reports.csv?day=&mountpoint=` | compte connecté (propriétaire : ses bases) / admin / compte connecté | hub C seul ; rapport de qualité par base et par jour UTC, éteint par défaut : réglage, règles, jours, verdict de chaque base (`passed`, `failed`, `unknown`) ; `PUT {enabled}` journalisé (`quality_reports_on`, `quality_reports_off`) (`docs/hub-c/rapport-qualite-jour.md`) |
| `GET /bases/{mp}/quality-reports?days=` | compte connecté (propriétaire : ses bases) | hub C seul ; rapports complets d'une base, du plus récent au plus ancien (`days` de 1 à 182, 30 par défaut) : pour chaque critère, résultat, raison, seuil, pire valeur et son heure, durée mauvaise, part mesurée |
| `GET /me/channels` · `PATCH /me/channels` | tous | canaux de notification personnels (alertes de surveillance sur ses propres bases). Lecture : `{email, telegram_chat_id, webhook_url, email_available, telegram_available}`. Avec `?watch=true` (hub C, personnel seulement), ajoute `watch`, la veille du hub par la machine : `{etat, canaux, envoi_ok, envoi_at}` ; `etat` : `active`, `eteinte` (aucun canal réglé), `absente` (pas installée), `muette` (plus de nouvelles depuis 15 min), `illisible` ; jamais une adresse ni un jeton. Modification : `{telegram_chat_id?, webhook_url?, email?, current_password?}`, seuls les champs donnés changent (une adresse vide retire le courriel). Changer (ou retirer) l'adresse de courriel du compte exige `current_password`, le mot de passe actuel : sans lui, `400` « mot de passe actuel requis pour changer l'adresse de courriel » et rien n'est enregistré ; mot de passe faux : `400` « mot de passe incorrect » ; compte d'agent : `403`. Renvoyer la même adresse, ou ne changer que Telegram ou le webhook, ne le demande pas. Le changement est noté au journal de modération (`email_changed`, sans l'adresse). Raison : c'est à cette adresse qu'arrive le lien de « mot de passe oublié » |
| `POST /bases/bulk` | operator | action groupée : `{"mountpoints": [...]}` ou `{"filter": {origin, state, q, qc, bench}}` (mêmes critères que la liste), et `"set": {qc_enabled, ppp_enabled, rtk_enabled, ginan_enabled, vbs_excluded, vpn_required, near_excluded, near_reason}` ; rend `{selected, changed}`, et avec `near_excluded` : `near: {changed: [noms réellement changés], skipped}` et `caster_reloaded` ; 5000 bases au plus |
| `PATCH /bases/{mp}` `{ref_epoch, ref_vx?, ref_vy?, ref_vz?}` | operator | hub C seul ; date (année décimale) et vitesse (m/an) de la position de référence ; `ref_epoch` 0 les efface, une position ou un repère changé aussi. Rendues par `GET /bases` et `GET /bases/{mp}`, `null` si inconnues (`docs/hub-c/point-reference.md`) |
| `PATCH /bases/{mp}` `{near_excluded, near_reason?}` | operator | hub C seul ; retire une base de NEAR (`true`, motif facultatif de 80 caractères) ou la rend (`false`) ; elle reste utilisable par son nom. Fiche et liste portent alors `near: {excluded, reason, pending, excluded_at, moved_at, moved_state, reserved}`, clé absente quand rien n'écarte la base. `caster_reloaded: false` : enregistré, pas encore appliqué (`docs/hub-c/near-bases.md`) |
| `PATCH /bases/{mp}` `{lat, lon}` | owner | hub C : un simple propriétaire ne peut pas s'écarter de plus de 500 m de la dernière 1005 ou 1006 reçue de sa base (409 `position_far`) ; les deux coordonnées, dans le globe (400 `position_incomplete`, `position_invalid`). Sans 1005 connue : gardée, `near.pending: "owner_position"`, hors de NEAR jusqu'à confirmation. Une base mise en service automatiquement porte `"automatic_service"` jusqu'au contrôle de sa position. Un opérateur enregistre la position qu'il veut (`docs/hub-c/near-bases.md`) |
| `POST /near/preview` | operator | hub C seul ; effet d'un tel changement sur les rovers connectés, en nombres seulement : `{"mountpoints": [...]}` ou `{"filter": {...}}`, et `"near_excluded": bool` ; `"single": true` pour l'effet d'un `PATCH` ; n'écrit rien ; 20 par minute et par compte ; `state: "unknown"` quand l'effet n'est pas connu (`docs/hub-c/near-bases.md`) |
| `GET /near/state` | operator | hub C seul ; `caster_pending: true` tant que le caster n'a pas repris la dernière table écrite |
| `POST /bases/{mp}/state` | operator | `validation`, `active`, `degraded`, `quarantine` (retirée et source coupée), `archived` |
| `DELETE /bases/{mp}` | operator | archivage |
| `POST /bases/{mp}/credentials` | owner/operator | nouveau mot de passe NTRIP de la source |
| `POST /decipede/network` · `GET /decipede/network` | admin / operator | jeton de réseau des stations Decipede (contrat 16) : `CONFIG_URL` rendue **une seule fois** ; état sans le jeton. Éteint d'origine : premier jeton refusé (`403 feature_disabled`) sans `HUB_DECIPEDE=on` ; un jeton présent se renouvelle toujours |
| `GET /decipede/seen` · `DELETE /decipede/seen/{id}` | operator | stations Decipede vues (bon jeton) mais non associées ; `PATCH /bases/{mp}` `{"decipede_id": "…", "decipede": {…}}` associe |
| `GET /decipede/{jeton}/config.json?b=<id>` · `POST /decipede/{jeton}/telemetry?b=<id>` · `GET /decipede/{jeton}/firmware.json` · `…/firmware/{fichier}` | jeton de réseau | ce que le firmware Decipede appelle : configuration (< 4 Kio, ETag/304 ; position fixe seulement si elle est contrôlée, `decipede_position` dans `GET /bases`), télémétrie (202, constats), manifeste et images OTA (`HUB_DECIPEDE_DIR`) |
| `POST /updates/releases/upload` (en-têtes `X-Version`, `X-Edition`, `X-Arch`, `X-Notes`, corps = binaire ELF) · `GET /updates/releases` · `DELETE /updates/releases/{id}` | admin / operator / admin | versions de Station de RTK Community publiées et signées (Ed25519, contrat 17) ; la clé publique est dans `GET /meta` (`update_signing_key`) |
| `GET /updates/releases/{id}/binary` · `GET /updates/releases/{id}/signed.json` | operator | binaire publié et son `{manifest, signature}`, pour une mise à jour manuelle depuis la page de la Station (clé épinglée dans `[station] update_signing_key`) |
| `POST /updates/signing-key/rotate` (`{"reason", "force": true}` ; 409 sans `force`) | admin (double authentification) | nouvelle clé de publication : déclaration signée par l'ancienne et la nouvelle (`/meta` → `update_key_rotations`), versions et firmwares re-signés, événement `update_key_rotation` aux bases |
| `POST /updates/rollouts` `{release_id, name, select{mountpoints,network,all}, batches[{at_utc, share|mountpoints, min}], window_min, jitter_min, max_failures}` · `GET /updates/rollouts` · `GET /updates/rollouts/{id}` · `POST …/{id}/cancel` · `POST …/{id}/resume` | operator | plans de déploiement par lot et par heure ; états par station (planned, served, downloading, applied, confirmed, failed, rolled_back, skipped, cancelled) ; pause automatique au-delà de `max_failures` |
| `GET /updates/fleet` | operator | effectif par édition, architecture et version (confirmations et métadonnées) |
| `GET /station/update` · `GET /station/update/{id}/binary` · `POST /station/update/{id}/report` | jeton de station | ce que lit et rapporte la station (contrat 17) |
| `POST /receivers/firmwares/upload` (en-têtes `X-Brand`, `X-Product`, `X-Version`, `X-File-Name`, `X-Notes`, corps = fichier .suf ou .pkg) · `GET /receivers/firmwares` · `DELETE /receivers/firmwares/{id}` | admin / operator / admin | firmwares des récepteurs Septentrio et Unicore déposés et signés (contrat 18) ; u-blox refusé (firmware fermé) |
| `POST /receivers/updates` `{firmware_id, mountpoints, not_before_utc?, window_min?}` · `GET /receivers/updates?mountpoint=` · `POST /receivers/updates/{id}/cancel` | admin / operator / admin | ordres de mise à jour du récepteur par base (un en cours au plus) ; états planned, served, downloading, running, installed, failed, refused, cancelled (expired : fenêtre passée sans réponse) |
| `GET /station/receiver-update` · `GET /station/receiver-update/{id}/file` · `POST /station/receiver-update/{id}/report` | jeton de station (`receiver:update`, tunnel) | ce que lit et rapporte la station (contrat 18) |
| `GET /bases/{mp}/receiver` | operator ou propriétaire | ce que le hub sait du récepteur : 1033, matériel déclaré (document 12), dernière télémétrie, constats du flux, version de la Station, ordres de mise à jour |
| `GET /bases/{mp}/qc?hours=` | viewer | série QC (agrégée au-delà de 6 h) |
| `GET /bases/{mp}/positions` | viewer | historique des positions (1005, déclarée, manuelle) |
| `POST /bases/{mp}/vpn` · `DELETE /bases/{mp}/vpn` | owner/operator | pair WireGuard (configuration rendue une fois) |
| `GET /vpn` | operator | état du tunnel et pairs |
| `GET /benches` · `POST /benches` · `GET /benches/{name}` | viewer / operator | bancs et comparaison (écarts E/N/U, satellites, scores) |
| `GET /sessions?active&kind&mountpoint` | viewer | sessions (hors appels admin ; `hub` = abonnements internes) |
| `DELETE /sessions/{caster_id}` | operator | coupe une session dans le caster |
| `GET /rovers` | viewer | rovers connectés : classe d'usage, logiciel, fix (qualité, satellites, HDOP, âge), base servie, distance, vitesse, % fixe, TTFF, signalements ouverts |
| `GET /rovers/{id}` | viewer | une session : résumé, temps par qualité et par classe, trace (≈10 m) si les traces des rovers sont gardées (réglage de Vigie, aucune par défaut), signalements |
| `POST /rovers/{id}/drop` | operator | coupe la session (`{"reason"}`), journalisé |
| `GET /rovers/stats?days&mountpoint` | viewer (owner : une de ses bases) | sessions, heures, % fixe, TTFF médian, par classe, logiciel, base, distance, heure ; carte de densité (mailles de 0,1° vues par ≥ 3 sessions) ; hub C seul : `hours` (1 à 24 : sessions actives dans les H dernières heures, durées et temps par qualité ramenés à la part passée dans la fenêtre, `days` null) et `max_km` (sessions de distance connue et inférieure, signalements par adresse exclus ; pour un compte IA, ramené à 5, 10, 20, 35, 50 ou 20 000), champs `window_hours` et `max_km` en plus ; sans ces deux paramètres, réponse identique au Rust |
| `GET /rovers/map` | viewer | GeoJSON : rovers connectés (≈100 m), bases |
| `GET /moderation/flags?open&limit` · `POST /moderation/flags/{id}/ack` | viewer / operator | signalements par session ou par adresse |
| `GET /moderation/flags/summary` | viewer | signalements ouverts : total, avertissements (dont non acquittés), infos |
| `GET /moderation/blocks` · `POST /moderation/blocks` · `DELETE /moderation/blocks/{id}` | viewer / operator | blocages et quotas d'adresses (`{prefix, reason, quota, hours, drop_sessions}` ; `quota` : 0 bloque, un nombre limite, `2147483647` laisse sans limite et ne bannit jamais l’adresse entière) écrits dans la blocklist du caster. `203.0.113.77/24` est enregistré `203.0.113.0/24`, le même réseau. `caster_pending: true` : pas encore en service, `caster_refused` dit si le caster a refusé la liste ou s’il ne répond pas |
| `GET /moderation/bans` · `POST /moderation/bans/{id}/lift` | viewer / operator | hub C seul (le Rust répond 404) ; bannissements en cours du caster après des mots de passe faux, lus en direct et jamais enregistrés : `{total, bans[{id, kind, ip, role, account, seconds, count}]}`, `kind` valant `address` (adresse entière) ou `account` (un compte depuis cette adresse). Levée : corps `{kind}`, réponse `{id, lifted, ip}`, journal de modération `lever_bannissement` ; 404 si le bannissement est déjà fini, 502 si le caster ne répond pas |
| `GET /moderation/journal` | viewer | actions de modération (couper, bloquer, limiter, débloquer, acquitter) |
| `GET /stats/network?hours=` | viewer | trafic horaire, sessions, top mountpoints |
| `GET /stats/network/concurrent?hours=&mountpoint=` · `GET /stats/network/peaks?days=&mountpoint=` | viewer (owner : une de ses bases) | hub C seul (le Rust répond 404) ; rovers simultanés, calculés de la table `traffic` (somme par minute des `clients_max` des points de montage), rien de nouveau collecté. `concurrent` : `{hours, step_min, mountpoint, clients_by_minute[{at, clients}], peak{at, clients}, peak_today{at, clients}}`, `hours` 1 à 168 (24 par défaut), un point par minute jusqu'à 24 h puis le plus haut de chaque tranche de `step_min` minutes (1 440 points au plus) ; minute sans relevé absente ; `peak_today` depuis 0 h UTC. `peaks` : `{days, mountpoint, peaks[{day, rovers_max, at}]}` par jour UTC, `days` 1 à 182 (30 par défaut) ; en cas d'égalité, la première minute |
| `GET /stats/bases/{mp}?days=` | viewer | trafic et disponibilité quotidiens |
| `GET /stats/flows?minutes=` | staff | hub C seul (le Rust répond 404) ; débits par lien, calculés de la table `traffic`, rien de nouveau collecté : `{minutes, flows[{mountpoint, kind, rx_bytes, tx_bytes, rx_bps, tx_bps, clients_max}], by_kind[{kind, mountpoints, rx_bytes, tx_bytes, rx_bps, tx_bps}], total{rx_bytes, tx_bytes, rx_bps, tx_bps}, sky{bases, bursts, conform_pct}}` ; `minutes` 1 à 1 440 (5 par défaut) ; `rx` = reçu par le hub (sources, amont), `tx` = envoyé (rovers, abonnés) ; débits moyens en bit/s sur toute la fenêtre ; `kind` : `virtual` (virtuels du caster, VBS et son amont `<vbs>:vbsd`), `ssr` (sorties combiné, Ginan, éphémérides), `transformation` (cible d'un relais), `base`, `other` ; `sky` : salves de messages RTCM analysées par mh-qc sur la fenêtre (`stream_sky`) : bases vues, salves, part (%) des salves dont la suite de messages est la suite habituelle de leur base (`null` sans salve) |
| `GET /moderation/base-rules` | staff | hub C seul (le Rust répond 404) ; règles automatiques des bases (migration 0164) : `{rules[{code, enabled, updated_at}], thresholds{silent_min, altitude_m}, findings[{mountpoint, code, since, …}], history[{mountpoint, at, from, to, by, reason}], decisions{mp: {at, from, to, by, reason}}}` ; codes `muette`, `deplacee`, `hors_plaque`, `altitude`, `mobile`, `mer` |
| `PUT /moderation/moved-action` | operator | hub C seul (le Rust répond 404). Corps `{action}` avec `notify`, `degrade` ou `cut`. Écriture atomique de la règle et des actions. Réponse `{action}`. Action inconnue 400. Le GET des règles indique `moved_action`, y compris `custom`. |
| `POST /moderation/bases/{mp}/motion-seen` | operator | hub C seul (le Rust répond 404). Sans corps. Réponse `{mountpoint, seen_at, deviation_mm_yr}`. Le constat reste vu 120 jours si la hausse ne dépasse pas 5 mm/an. Base absente 404, aucun mouvement à marquer 409. |
| `GET /moderation/base-rules/history` | staff | hub C seul (le Rust répond 404). Sans corps. `before=history_next`, puis `before=next`. Limite `limit` de 1 à 100, 30 par défaut. Réponse `{items, next}`, avec `next=null` en fin de liste. Curseur illisible ou limite non entière 400. |
| `PUT /moderation/base-rules/{code}` | operator | hub C seul ; `{enabled: bool}` → `{code, enabled}` ; code inconnu 404 ; journal de modération `regle_base_on`/`regle_base_off` |
| `GET /stats/export.csv?days=` | viewer | export CSV |
| `GET /stats/availability?hours=&days=&mountpoint=&country=` | viewer (owner : une de ses bases) | hub C seul (le Rust répond 404) ; collecte « disponibilite », éteinte par défaut. Part du temps où les bases actives ou dégradées avaient leur source branchée, relevée toutes les 5 s par quart d'heure : `{enabled, since, hours, days, step_s, mountpoint, country, pct, polls, slots[{at, active, total, pct}], by_country[{country, bases, pct}], outages[{from, to}]}` ; `hours` 1 à 168 (24 par défaut, pas de 900 s), `days` 1 à 182 (pas d'un jour UTC, prime sur `hours`) ; `pct` en %, `null` sans relevé ; `outages` seulement avec `mountpoint` |
| `GET /stats/rovers/distinct?days=&mountpoint=` | viewer (owner : une de ses bases) | hub C seul (le Rust répond 404) : `{enabled, since, days, mountpoint, from, distinct_rovers, served_hours, sessions}` ; `days` 1 à 182 (30 par défaut), jours UTC aujourd'hui compris, `from` = début de la fenêtre ; `distinct_rovers` : empreintes différentes de la collecte « rovers_distincts » (personnelle, éteinte par défaut ; `null` si éteinte) ; `served_hours` (1 décimale) et `sessions` : sessions de rover qui touchent la fenêtre, durée comptée dans la fenêtre, toujours rendues |
| `GET /stats/rtcm/counts?hours=&mountpoint=` | viewer (owner : une de ses bases) | hub C seul (le Rust répond 404) ; collecte « rtcm », éteinte par défaut, remplie par mh-qc pour les bases suivies par le contrôle qualité : `{enabled, since, hours, mountpoint, from, observed_s, messages, bytes, messages_per_hour, by_type[{type, n, bytes, bytes_pct, per_hour, cadence_s}]}` ; `hours` 1 à 4368 (1 par défaut), heures entières UTC, l'heure en cours comprise ; `bytes` : octets de trame complète ; `observed_s` : secondes de flux analysées (toutes bases additionnées sans `mountpoint`) ; `per_hour` et `messages_per_hour` = n × 3600 / `observed_s` ; `bytes_pct` en % ; `cadence_s` = `observed_s` / n, avec `mountpoint` seulement (sinon `null`) |
| `GET /collectes` · `PUT /collectes/{name}` `{enabled}` | staff / admin | hub C seul : collectes de statistiques (`{collectes[{name, title, detail, personal, enabled, since, retention_days}]}`), éteintes par défaut ; l'allumage et l'extinction sont journalisés ; éteindre efface ce qui a été gardé (`erased` : lignes effacées) |
| `GET /alerts?open&mountpoint` · `POST /alerts/{id}/ack` | viewer / operator | alertes |
| `GET /transforms` · `POST /transforms` · `PATCH /transforms/{id}` · `DELETE /transforms/{id}` | viewer / operator | relais transformateur |
| `GET /rtcm/inspect/{mp}?seconds=&full=` | operator | écoute et décode un flux (rtcm-rs, MSM, IGS SSR) |
| `GET /caster/status` · `POST /caster/reload` | viewer / operator | état du caster, régénération + rechargement ; 502 `caster_unavailable` s’il ne répond pas, `caster_refused` s’il a refusé un fichier et garde l’ancien |
| `GET /ws` | viewer | événements : `live` (5 s), `qc`, `alert`, `alert_resolved`, `rover_flag`, `vbs_coverage`, `vbs_probe`, `ppp_state` |
| `POST /register` | public, si ouverte | inscription sans compte d'une base, **fermée d'origine** (403). Ouverte : 3 demandes en attente par adresse, 5 par réseau, 10 en tout, sans prendre les places des Stations ; une demande dont aucun flux n'est venu est effacée après le délai |
| `GET`, `PUT /register/settings` | équipe, administrateur | `{enabled, delai_jours}` (7 jours d'origine, de 1 à 90) |
| `POST /ingest/telemetry` | jeton de base | télémétrie (voir les propositions) |

| `GET /vbs` · `/vbs/decide` · `/vbs/coverage` · `/vbs/probes` · `/vbs/stats` | viewer / operator | station virtuelle, état et suivi |
| `GET /vbs/bases` · `/vbs/coordinates` · `/vbs/rovers` | viewer | ouvert d’origine, fermé par [VBS_ADMIN=0](hub-c/administration-vbs.md), sessions limitées pour le lecteur |
| `PUT /vbs/coordinates` · `DELETE /vbs/coordinates/{mp}` · `POST /vbs/reload` | operator | sauf VBS_ADMIN=0, références et régénération |
| `POST /vbs/probes` · `PATCH /vbs/probes/{id}` · `DELETE /vbs/probes/{id}` | operator | sauf VBS_ADMIN=0, gestion des sondes |

Moteur GNSS ([moteur.md](moteur.md)) :

| Méthode et chemin | Rôle minimal | Description |
| --- | --- | --- |
| `GET /ppp` | viewer | réglages (mountpoint SSR, cadence, seuil, AR), état PPP de chaque base `ppp_enabled`, état du combiné |
| `PATCH /ppp` | operator | `{ppp_mountpoint, ppp_interval_s, ppp_log_interval_s, ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint}` |
| `GET /ppp/bases/{mp}` | viewer | dernier état : statut, position, écarts E/N/U à la référence, écarts-types, satellites, fixation, moyenne des solutions fixées, flux |
| `GET /ppp/bases/{mp}/history?hours=` | viewer | historique des solutions |
| `POST /ppp/bases/{mp}/adopt?min_n=` | operator | adopte la moyenne des solutions fixées comme référence (`ref_source = ppp`) ; hub C : 409 si la dernière solution n'est pas fixe, est arrêtée ou a plus de 10 minutes |
| `GET /ppp/bases/{mp}/adoption`, `GET`/`PUT /ppp/adoption/settings` | viewer, admin pour `PUT` | hub C seulement : fiches d'adoption (état de la diffusion vérifiée) et minimum de solutions du serveur ; l'adoption y accepte `expected_generation`, le triplet facultatif `expected_x`, `expected_y`, `expected_z` (moyenne ECEF en mètres, 400 si incomplet, 409 si elle diffère de plus de 5 mm) et l'en-tête `Idempotency-Key` (`docs/hub-c/adoption-ppp.md`) |
| `POST /surveys/{id}/adopt` `{"point": "arp", "confirm"?: true, "expected_computed_at"?, "expected_reasons"?}` | operator | adopte le point d'un levé absolu calculé (`l1_pc`, `arp`, `marker`) ; hub C : 409 `survey_confirm_required` si le levé est douteux et `confirm` absent, 409 `survey_changed` s'il n'est plus celui que décrivent les champs `expected_*`, 409 `survey_unreliable` s'il ne peut pas servir ; avis de chaque levé dans `adoption_checks` de `GET /bases/{mp}/surveys` (`docs/hub-c/adoption-leve.md`) |
| `PATCH /bases/{mp}` `{"ppp_enabled": true}` | operator | active le suivi PPP d'une base |
| `PATCH /bases/{mp}` `{"ginan_enabled": true}` | operator | donne la base à Ginan (mode réseau) ; `ginan_id` (4 caractères) est attribué au premier passage de `gnss-ssr` et ne change plus ; la base est écartée sans antenne réelle ni position de référence (raison dans `GET /ssr` → `ginan.skipped`) |
| `PATCH /bases/{mp}` `{"reset_reference": true}` | operator | revient à la position déclarée par la station (dernière 1005 enregistrée, vide s'il n'y en a pas) ; c'est une position d'antenne : un `ref_point` `marker` est effacé |
| `PATCH /bases/{mp}` `{"rtk_enabled": true, "rtk_reference": "CT01"}` | operator | contrôle par ligne de base RTK depuis une base voisine (référence automatique si vide) ; état `rtk` dans `GET /bases/{mp}` ; `PATCH /ppp {"rtk_max_km"}` règle le rayon |
| `POST /network/adopt {"mountpoints"?, "expected_de"?, "expected_dn"?, "expected_du"?}` | operator | aligne les positions de référence sur l'ajustement réseau (toutes les stations identifiables, ou la liste) : `ref_source = réseau` ; une base au repère au sol est écartée (`refused`), 409 s'il n'y a qu'elle ; hub C : `expected_*`, écart montré (m) pour une seule base, 400 si incomplet, 409 s'il a changé de plus de 5 mm |
| `GET /network` | staff | ajustement réseau : `stations` (verdict `moved`/`ambiguous`/`stable`, déplacement E/N/U, position corrigée, poids final, liaisons, taille de composante) et `links` (état de chaque liaison base ← référence) ; aussi `rtk_links` et `network` dans `GET /bases/{mp}` ; `PATCH /ppp {"rtk_neighbours"}` (1 à 6) |
| `GET /bases/{mp}/network?hours=` | viewer (owner : ses bases) | historique du déplacement estimé par le réseau (un point toutes les 10 min) et vitesse de dérive E/N/U en mm/jour (régression, 6 h de données au moins) |
| `GET /bases/{mp}/rtk?hours=` | viewer (owner : ses bases) | historique de la ligne de base par tranche : écarts E/N/U à la position déclarée, σ, satellites, part fixée, référence |
| `GET /bases/{mp}/hybrid?hours=` | viewer (owner : ses bases) | historique du couplage RTK + PPP par tranche : écarts E/N/U, σ, χ², poids RTK, part des époques couplées et incohérentes ; état courant dans `hybrid` de `GET /bases/{mp}` (mode, voisine appariée, compteurs, `inconsistent_since`) ; alerte `hybrid:inconsistent:{mp}` après 10 min de désaccord |
| `GET /ssr` | viewer | configuration de la combinaison, sources et leurs états, état du combiné (dont `atmo` : champ régional VTEC/ZWD publié), consommateurs ; par source, `daily` : écarts au combiné des 14 derniers jours UTC (`day`, `samples` et `ok_samples` relevés par minute, `rms_mean` et `rms_max` radial, tangentiel, normal, horloge en m ; seuils d'écarts faibles 5, 10, 10, 10 cm) ; `ginan` : dernière génération de la configuration de Ginan (`status` disabled, no_dir, written, unchanged ou error ; `stations` données à Ginan avec leur identifiant et leur antenne ; `skipped` avec la raison ; `written_at`) |
| `GET /ssr/history?hours=&source_id=` | personnel | hub C seul (le Rust répond 404) ; collecte « ssr_ecarts », éteinte par défaut : chaque minute, mh-poller recopie les écarts au combiné (`rms` de `GET /ssr`) de chaque source comparée dans les 2 dernières minutes. `{enabled, since, hours, source_id, step_s, from, sources[{source_id, name, points[{at, n, radial, along, cross, clock}]}]}` ; `hours` 1 à 4368 (24 par défaut) ; `step_s` 60 jusqu'à 24 h, puis 60 × ⌈hours / 24⌉ (1 440 points au plus par source) ; `radial`, `along` (tangentiel), `cross` (normal), `clock` : moyennes du pas, en m ; `n` : minutes relevées dans le pas. L'orbite de départ de Ginan et les bases écartées sont déjà dans `GET /ssr` (`config.ginan_orbit_mountpoint`, `ginan.skipped`) |
| `GET /ssr/ages`, `GET`/`PUT /ssr/ages/settings` | viewer, admin pour `PUT` | hub C seul (le Rust répond 404) ; réglage « âges par constellation », éteint par défaut (`{enabled, origin, default_enabled, setting_unreadable}` ; `PUT {enabled}` journalisé, éteindre efface). Allumé, mh-ssr écrit toutes les 10 s, par source SSR : `{enabled, sources[{source_id, name, mountpoint, updated_at, record_age_s, ages{thresholds{orbit_s, clock_s}, total, constellations{G, E, …}}}]}`, chaque groupe `{satellites, usable, orbit, clock}` et chaque série `{n, median_s, p95_s, max_s}` (s, dixième ; `null` si vide). Exploitable : orbite et horloge présentes et pas plus vieilles que les seuils du moteur (120 s et 60 s). `GET /ssr` est inchangé (`state.age_*_s` reste l'âge de la correction la plus récente) (`docs/hub-c/ssr-observe.md`) |
| `GET /ssr/ginan/observation`, `GET`/`PUT /ssr/ginan/observation/settings` | viewer, admin pour `PUT` | hub C seul (le Rust répond 404) ; réglage « Ginan observé », éteint par défaut (même forme que ci-dessus ; `PUT {enabled}` journalisé, éteindre efface ; éteint, le hub ne se connecte pas au flux). Allumé, mh-poller lit toutes les 30 s le point de montage de Ginan sur le caster du hub (compte de service, 15 s au plus) : `{enabled, observation: null \| {checked_at, check_age_s, state: absent\|muet\|perime\|publie, cause, requested{ginan_enabled, mountpoint, ssr_enabled, config_status, stations, source_live}, observed{bytes, ssr_messages, messages{type: n}, ages, newest_orbit_s, newest_clock_s}, divergence{active, code, cause, since}}}` ; `since` reste celui du début tant que la même divergence dure. `GET /ssr` est inchangé (`docs/hub-c/ssr-observe.md`) |
| `PATCH /ssr` | operator | `{enabled, output_mountpoint, update_interval_s, max_clock_dev_m, max_orbit_dev_m, min_providers, phase_bias_from, provider_id, solution_id, eph_enabled, eph_mountpoint, ginan_enabled, ginan_mountpoint, ginan_orbit_mountpoint}` ; `ginan_orbit_mountpoint` : `null` = sortie combinée, `""` = éphémérides radiodiffusées seules, sinon un point de montage SSR du caster ; le mot de passe de la source Ginan (généré) n'est jamais rendu |
| `POST /ssr/sources` · `PATCH /ssr/sources/{id}` · `DELETE /ssr/sources/{id}` | operator | sources `{name, kind: ssr|eph, host, port, mountpoint, username, password, auth_env, weight, enabled, notes, failover_group, priority}` ; `password` n'est jamais rendu (`has_password` ; vide dans un PATCH : retiré) ; `auth_env` est un **nom de variable** d'environnement de secours ; `weight` 0 : **observateur**, comparé au combiné (décalage d'horloge, écarts RAC) sans y entrer (7/11) ; un poids > 0 pour la source `ginan` est refusé (409) quand Ginan part des orbites combinées (écho) ; les sources `ssr` d'un même `failover_group` se remplacent par `priority` croissante (`state.active` : source en service) |

Hors `/api/v1` : `GET /health` (sonde ; `status` vaut `degraded` si la base de données ne répond pas ou,
hub C seul, si `poller` vaut `false` : tâches de fond arrêtées ou bloquées), `GET /metrics` (Prometheus), `GET /` (interface web).

## Accès d’un logiciel

Dans **Comptes et droits → Clés d’API**, un administrateur crée une clé par logiciel.
Aucune clé à l’installation. Choisissez un nom, un droit et une durée de 1 à 365 jours.
Copiez la clé à sa création. Le logiciel la transmet par HTTPS dans l’en-tête
`Authorization: Bearer`. Conservez-la dans le coffre du logiciel et en dehors des
URL, journaux et fichiers partagés.

| Droit | Appels |
|---|---|
| `status:read` | `GET /api/v1/integrations/status` donne l’heure, le nombre de bases locales actives et, parmi elles, celles vues depuis moins de deux minutes. |
| `rovers:manage` | `GET` et `POST /api/v1/rover-accounts`, `PATCH` et `DELETE /api/v1/rover-accounts/{id}`. |

Les droits sont séparés. Une demande de compte, la gestion des administrateurs
et les mises à jour restent hors de ces droits. Pour un compte de rover, vérifiez
aussi `caster_reloaded` dans la réponse. Si le rechargement est en attente,
l’écriture est déjà faite. Vérifiez la liste avant de réessayer.

Choisissez **Retirer**, puis confirmez. Le retrait prend effet à l’appel suivant.
L’expiration, la désactivation du compte émetteur, la perte de son rôle ou le
changement de génération de ses sessions invalident aussi la clé.
Le journal associe chaque appel autorisé à la référence de la clé et à
l’administrateur émetteur. Il indique l’opération demandée. La réponse HTTP
indique son résultat. La base conserve une empreinte, sans la clé en clair.

[Contrat OpenAPI des huit opérations](contrat-api-gestion/openapi.json).

## Règles du relais transformateur

```json
{
  "position_from_reference": true,
  "rewrite_position": [4627851.765, 119640.071, 4372993.526],
  "keep_types": [1005, 1074, 1084, 1094],
  "drop_types": [1230],
  "min_interval_s": { "1033": 30 }
}
```

`position_from_reference` diffuse l'ARP : une référence au repère au sol (`ref_point` = `marker`) est montée de `arp_height_m` ; sans hauteur, ou si la Station en déclare une autre, le relais attend et le dit (`docs/hub-c/point-reference.md`). Quitter `marker` par `PATCH /bases/{mp}` demande aussi `ref_x`, `ref_y`, `ref_z`.
`position_from_reference` et `rewrite_position` sont exclusifs, de même que `keep_types` et `drop_types`.
Une liste `keep_types` vide laisse tout passer. Le hub accepte des règles qui ne laissent aucune observation (flux de position ou d'éphémérides) ; la page **Transformations** de Vigie le signale.
Le flux corrigé est publié sous `target_mount` (ajouté à la sourcetable avec la position de la base source).

## Évaluation des rovers

Elle repose sur la GGA que chaque rover envoie au caster, quand le caster la publie dans
`/adm/api/v1/net`. Sans cette donnée, `/rovers` liste les sessions sans évaluation. L'API
d'administration du caster livré est dite « pas encore finie » dans `caster/README.md`.

| Classe | Règle (fenêtre de 10 min, vitesses moyennées sur 30 s) |
| --- | --- |
| `position_fixe` | heure UTC de la GGA figée, ou position strictement identique en autonome/DGNSS pendant ≥ 60 s |
| `statique` | toutes les positions dans un rayon de 1 m (fixe), 2,5 m (flottant) ou 15 m (autonome) |
| `drone` | montée ou descente ≥ 1 m/s sur ≥ 10 m de dénivelé, ou logiciel de station sol et en mouvement |
| `agricole` | 1,5 à 16 km/h avec au moins deux demi-tours, ou logiciel agricole (AgOpenGPS) |
| `vehicule` | ≥ 16 km/h (médiane) ou ≥ 29 km/h (90 %) |
| `pieton` | 1 à 8 km/h |
| `mobile` | autre mouvement |

Les seuils tiennent compte de la précision des positions publiées par le caster (flottants 32 bits,
environ 0,4 m en latitude). Le logiciel est déduit du User-Agent (RTKLIB, Emlid, SW Maps, Lefebure,
QField, u-blox, AgOpenGPS, stations sol de drone…).

| Signalement | Niveau | Déclencheur |
| --- | --- | --- |
| `gga_absente` | info | rover sur une base virtuelle (NEAR) sans GGA après 30 s |
| `gga_invalides` | warning | ≥ 5 GGA rejetées et au moins autant que de valides sur 10 min |
| `gga_trop_frequente` | info | plus de 2 GGA par seconde |
| `saut_position` | warning | déplacement > 1 km à plus de 540 km/h entre deux GGA |
| `hors_couverture` | info | distance à la base servie au-delà du réglage NEAR (50 km d’origine) |
| `position_fixe` | info | classe `position_fixe` |
| `sessions_multiples` | info | plus de `ROVER_MAX_SESSIONS_PER_IP` (10) sessions simultanées depuis une adresse |
| `reconnexions` | warning | plus de `ROVER_MAX_RECONNECTS_10MIN` (30) connexions en 10 min depuis une adresse |

Les signalements se ferment d'eux-mêmes quand la condition disparaît ou que la session se termine.
Aucune action n'est automatique : couper, bloquer ou limiter reste une décision d'opérateur.

### Trajet des corrections

`GET /api/v1/corrections` renvoie `rtkc.corrections/1` sans paramètre ni mise en cache.
Lecture par l’équipe (401 sans connexion, 403 pour le propriétaire d’une base).
Voir [le contrat et les limites](hub-c/corrections.md).

### Position des bases

`GET /api/v1/positions` est réservé à l’équipe. Les filtres `state` et `q` portent sur la liste
et laissent les totaux globaux inchangés. La liste accepte `offset` de 0 à 100000 et `limit`
de 1 à 200 (50 par défaut). Utiliser `points=0` pour omettre la cible lors de la pagination.

La réponse de `GET /api/v1/positions` indique aussi `rtk_neighbours` (nombre de voisines configuré) et `ssr_age_s` (plus petit âge SSR valide parmi les solutions fixes de moins de dix minutes). Ces deux champs valent `null` en l’absence de valeur.

### Réglages du réseau NEAR

L’équipe lit `GET /api/v1/near`. Les administrateurs peuvent modifier `enabled`, `hysteresis_m` et `alert_km`
avec `PUT /api/v1/near`. Une clé omise reste inchangée. `POST /api/v1/near/settings/preview`
simule une autre avance et partage le quota de 20 aperçus par minute et par compte.
Voir [NEAR](hub-c/near-bases.md) pour les limites de lecture et les valeurs permises.
