# Hub RTK Community en C.
#
#   make              mh-backoffice (serveur) + outils de mh_auth (-O2, avertissements = erreurs)
#   make normes       tout compiler en C23 sans avertissement avec gcc 14 ET clang 18
#   make check        tous les essais unitaires sous AddressSanitizer + UndefinedBehaviorSanitizer
#   make              … et mh-hubctl (outil d'exploitation, bin/hubctl.rs)
#   make valgrind     les mêmes essais, compilés sans assainisseurs, sous valgrind (fuites comprises,
#                     code 99 à la moindre erreur)
#   make fuzz         fuzzing libFuzzer (FUZZ_SECONDS par cible, 60 par défaut)
#   make fuzz-flux    les quatre cibles des flux et fichiers GNSS reçus (CI, fuzz.yml)
#   make banc         banc de comparaison Rust/C (RUST=binaire backoffice du hub Rust)
#   make essai-corps  essais de sécurité de la lecture du corps des requêtes (banc préparé)
#   make essai-bascule  routes du contrôle de bascule, hub C seul sur une base jetable
#   make essai-secours-caster  état du décideur de bascule du caster (lecture seule), base jetable
#   make routes-check cohérence de src/routes_table.c (source C éditée à la main) et, tant que le
#                     hub Rust existe, parité avec son routeur
#   (sans crates/hub : comparaisons au Rust de make check sautées avec « SAUTÉ », EXIGER_RUST=1 pour
#    les exiger ; preuves de parité demandées à la main : échec clair. docs/hub-c/sortie-du-rust.md)
#   make sql-check    vérifie qu'aucune requête SQL n'est construite à l'exécution
#   make compare      comparaison de mh_auth, du QR code et de l'adresse otpauth avec l'oracle
#                     Rust (ORACLE=…/hub-auth-oracle)
#   make oracle       construit l'oracle Rust de mh_auth (espace de travail séparé dans oracle/)
#   make oracle-markdown  oracle Rust du rendu Markdown (pulldown-cmark, oracle-markdown/)
#   make compare-markdown différentiel du rendu Markdown (src/markdown.c) contre l'oracle :
#                     manuel réel + MD_DOCS documents aléatoires (graine MD_GRAINE)
#   make markdown-tables  régénère src/md_tables.h (entités, ponctuation, repliement de casse)
#   make oracle-gnss  construit l'oracle Rust des calculs GNSS (oracle-gnss/ : RINEX, PPK, gzip…)
#   make compare-gnss calculs GNSS du hub C (mh-gnss) contre l'oracle (ORACLE_GNSS=…/hub-gnss-oracle)
#   make compare-mcp  serveur MCP mh-mcp contre rtkc-mcp Rust (RUST_MCP=…), faux hubs et vrai back-office
#
# Dépendances (Debian/Ubuntu) : gcc-14 clang-18 libevent-dev libssl-dev libpq-dev libjansson-dev
# libargon2-dev, clang pour le fuzzing, postgresql (initdb, pg_ctl) pour le banc.

SHELL   := /bin/bash
# Norme unique C23 : gcc 14 (gcc 13 ne connaît que c2x) et clang 18.
ifeq ($(origin CC),default)
CC      = gcc-14
endif
CLANG   ?= clang-18
PYTHON  ?= python3
FUZZ_SECONDS ?= 60
ORACLE  ?= $(or $(CARGO_TARGET_DIR),oracle/target)/release/hub-auth-oracle
MD_ORACLE ?= $(or $(CARGO_TARGET_DIR),oracle-markdown/target)/release/hub-markdown-oracle
MD_DOCS ?= 200000
MD_GRAINE ?= 2026
PULLDOWN_SRC ?= $(firstword $(wildcard $(HOME)/.cargo/registry/src/*/pulldown-cmark-0.12.2/src))
ORACLE_GNSS ?= $(or $(CARGO_TARGET_DIR),oracle-gnss/target)/release/hub-gnss-oracle
RUST    ?= $(or $(CARGO_TARGET_DIR),../../target)/debug/backoffice
# Sortie du Rust (docs/hub-c/sortie-du-rust.md, étape 1). Le hub Rust (crates/hub) reste la
# référence de parité tant qu'il existe (AGENTS.md § 1) ; le hub C se construit et s'essaie sans lui.
#   - comparaisons au Rust de « make check » (routes, requêtes, pages, outils MCP) : sautées sans le
#     Rust, avec un message « SAUTÉ » ; EXIGER_RUST=1 les rend obligatoires (échec sans le Rust) ;
#   - preuves de parité demandées à la main (oracles, banc, verif-*) : échec clair sans le Rust.
# Données du hub (pas du Rust) : migrations SQL et fichiers servis, dans crates/hub jusqu'à
# l'étape 4, puis dans ce dossier ; les deux emplacements sont cherchés, celui d'ici d'abord.
RUST_HUB_DIR := ../../crates/hub
HUB_RUST_PRESENT := $(wildcard $(RUST_HUB_DIR)/src/api/mod.rs)
HUB_MIGRATIONS ?= $(abspath $(firstword $(wildcard migrations $(RUST_HUB_DIR)/migrations)))
HUB_STATIC ?= $(abspath $(firstword $(wildcard static $(RUST_HUB_DIR)/static)))
export HUB_MIGRATIONS HUB_STATIC
INSTANTANE = docs/hub-c/instantane-parite.md
# Résultats du hub Rust figés avant son retrait : un jeu par preuve, chacun
# avec son LISEZ-MOI (commande, commit du Rust, date, sommes SHA-256), vérifié par reference-rust-check.
REF_RUST = tests/reference-rust
.PHONY: reference-rust-check
check: reference-rust-check version-check
# Numéros : le paquet (hub.Dockerfile) construit avec VERSION ; les références figées disent bien
# VERSION_REFERENCE, le numéro que portent les programmes des preuves.
.PHONY: version-check
version-check:
	@grep -q 'MH_VERSION_NUM="$$(cat c/rtkc-hub/VERSION)"' ../../deploy/docker/hub.Dockerfile || \
	  { echo "version-check : deploy/docker/hub.Dockerfile ne construit pas avec MH_VERSION_NUM=VERSION"; exit 1; }
	@grep -q 'NTRIP RtkcHub-internal/$(VERSION_REFERENCE)' $(REF_RUST)/verif-hub-complet/hub_complet__chaine.json || \
	  { echo "version-check : références figées sans le numéro $(VERSION_REFERENCE) (VERSION_REFERENCE)"; exit 1; }
	@echo "version-check : paquet $(VERSION), programmes des preuves $(MH_VERSION_NUM) (références figées : $(VERSION_REFERENCE))"
reference-rust-check:
	$(PYTHON) -I tools/reference_rust.py verifier
	$(PYTHON) -I tools/essai_reference_rust.py
# Les étapes de la tâche « Hub C contre hub Rust » (normes, check EXIGER_RUST=1, verif-csp) ne
# lancent aucun programme Rust, aucun oracle, aucun cargo : les comparaisons au Rust y lisent les
# références figées (docs/hub-c/sortie-du-rust.md, étape 1 bis). Contre-épreuve : 8 façons de rappeler
# le Rust, chacune relevée.
.PHONY: sans-rust-check
check: sans-rust-check
sans-rust-check:
	$(PYTHON) -I tools/sans_rust_check.py
	$(PYTHON) -I tools/essai_sans_rust_check.py
sauter_rust = echo "$(1) : SAUTÉ, hub Rust absent ($(RUST_HUB_DIR)) : pas de comparaison au Rust (dernier état comparé : $(INSTANTANE))"; \
	if [ -n "$(EXIGER_RUST)" ]; then echo "$(1) : EXIGER_RUST=1 : le hub Rust est exigé, échec"; exit 1; fi
exiger_rust = if [ -z "$(HUB_RUST_PRESENT)" ]; then \
	echo "$(1) : impossible, hub Rust absent ($(RUST_HUB_DIR)) ; dernier état comparé : $(INSTANTANE)"; exit 1; fi
# Numéro du hub : fichier VERSION (MAJEUR.MINEUR.CORRECTIF), relevé par tools/paquet/nouvelle-version.sh
# et contrôlé par tools/paquet/versions.py controle. Ne se lit plus dans Cargo.toml (hub Rust retiré).
VERSION := $(strip $(file < VERSION))
ifeq ($(VERSION),)
$(error numéro du hub illisible : fichier VERSION absent ou vide)
endif
# Les preuves comparent le hub C aux références figées du hub Rust (tests/reference-rust : banc,
# verif-integration, verif-hub-complet, effets de l'oracle…) et aux oracles Rust, qui portent le
# numéro du hub Rust au gel, VERSION_REFERENCE : agent NTRIP, en-têtes RINEX, santé, MCP, pages.
# Comme pour la Station (c_port/station/station.mk), les programmes construits ici portent ce
# numéro-là par défaut, et le paquet (image deploy/docker/hub.Dockerfile) donne
# MH_VERSION_NUM=$(VERSION). Les deux sont contrôlés par version-check (make check).
VERSION_REFERENCE := 0.1.0
MH_VERSION_NUM ?= $(VERSION_REFERENCE)
ifneq ($(shell printf '%s' '$(MH_VERSION_NUM)' | grep -Ex '[0-9]+\.[0-9]+\.[0-9]+'),$(MH_VERSION_NUM))
$(error MH_VERSION_NUM invalide : « $(MH_VERSION_NUM) » (MAJEUR.MINEUR.CORRECTIF attendu))
endif

STD     = c23
# -ffp-contract=off : aucune fusion multiplication-addition implicite (calculs GNSS identiques au
# bit près au Rust, qui n'en fait jamais implicitement).
WARN    = -std=$(STD) -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
          -Wsign-conversion -Wvla -Walloca -Wstrict-prototypes -Wformat=2 -Werror -ffp-contract=off
HARDEN  = -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE
LDHARDEN = -pie -Wl,-z,relro,-z,now
CFLAGS  ?= -O2 -g
# En-têtes des bibliothèques en -isystem : leurs propres écarts ne baissent pas nos options.
CPPFLAGS += -Iinclude -Isrc -I../../c_port/include -isystem /usr/include/postgresql -DMH_VERSION='"$(MH_VERSION_NUM)"'
LIBS    = -largon2 -ljansson -lcrypto
HUB_LIBS = -levent_openssl -levent_pthreads -levent -lssl -lcrypto -lpq -ljansson -largon2 -lz -lpthread -lm
# MH_RESERVE_ESSAI : réserve du disque réduite, réglable par les essais (src/disque_reserve.h).
SAN     = -O1 -g -DMH_RESERVE_ESSAI -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

# mh_auth (preuve de faisabilité, phase 1)
SRC     = src/auth.c src/b64.c
HDR     = include/mh_auth.h src/b64.h src/mh_common.h
# Socle (étape 0) : bibliothèque sans réseau ni base (fuzzable) + serveur.
CORE_SRC = src/buf.c src/http.c src/garde.c src/config.c src/maj_adresse.c src/log.c src/text.c src/resp.c \
           src/router.c src/routes_table.c src/serde.c src/chrono.c src/reports.c src/json.c src/ws.c
# Modules déjà portés en C (c_port/, gnss-codec) repris tels quels : geo::haversine_km.
CPORT_SRC = ../../c_port/src/gc_geo.c ../../c_port/src/gc_rtcm_full.c
# Port C de gnss-codec et gnss-engine (c_port/, lots 1 à 3, rattrapé sur le moteur de cette
# branche : voir docs/hub-c/suivi.md) : tramage RTCM, GGA, flux, RINEX, Hatanaka, contrôle des
# RINEX, ligne de base. Compilé avec les options de c_port (C23, -ffp-contract=off) dans une
# archive, avec et sans assainisseurs.
CPORT_DIR  = ../../c_port
CPORT_FLAGS = -std=$(STD) -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -I$(CPORT_DIR)/include
GNSS_SRC  = $(filter-out $(CPORT_DIR)/src/gc_geo.c $(CPORT_DIR)/src/gc_rtcm_full.c,$(wildcard $(CPORT_DIR)/src/*.c)) $(wildcard $(CPORT_DIR)/engine/src/*.c)
GNSS_HDR  = $(wildcard $(CPORT_DIR)/include/*/*.h $(CPORT_DIR)/engine/src/*.h)
GNSS_LIB  = $(B)/libgnss.a
GNSS_LIB_SAN = $(B)/libgnss-san.a
GNSS_LIB_FUZZ = $(B)/libgnss-fuzz.a
HUB_SRC  = $(SRC) $(CORE_SRC) src/db.c src/migrate.c src/mapi.c src/server.c src/routes_core.c src/repere_reference.c \
           src/quotas.c src/mfa.c src/comptes.c src/routes_comptes.c src/routes_users.c src/bootstrap.c src/premier_mdp.c src/qr.c src/mail.c src/castercfg.c src/rovers_comptes.c src/rovers_comptes_db.c src/near_db.c src/near.c src/routes_near.c src/routes_rovers_comptes.c src/prive.c src/routes_caster.c src/routes_bases.c src/routes_bases_w.c src/routes_sessions.c src/routes_ws.c src/fond.c src/query.c \
           src/outils_routes.c src/routes_series.c src/routes_stats.c src/routes_rovers.c src/vpn.c src/routes_vpn.c src/routes_register.c src/routes_static.c src/statics_carte.c src/routes_rover_apps.c src/routes_probes.c src/routes_vbs.c src/vbs.c src/vbs_runtime.c src/vbs_couverture.c src/journal.c src/ntrip.c src/rtcm_inspect.c src/routes_inspect.c src/routes_agent.c src/agent_auth.c src/routes_decipede.c src/routes_station_tokens.c src/routes_rover_public.c src/rover_bases.c src/pem.c src/tls.c src/station.c src/routes_station.c src/routes_station_w.c src/routes_station_advice.c src/advice.c src/routes_enrol.c src/routes_pairing.c src/routes_rover_devices.c \
           src/updates.c src/publication.c src/routes_updates.c src/routes_updates_st.c src/routes_receivers.c src/routes_rover_events.c src/routes_reports.c src/routes_search.c src/routes_decipede_fw.c src/decipede_position.c src/fleet.c src/fleet_db.c $(CPORT_SRC) \
           src/routes_public_casters.c src/fenetres.c src/routes_maintenance.c src/csp.c src/csp_releve.c src/routes_securite.c src/conservation.c src/conservation_db.c src/routes_conservation.c src/bascule.c src/routes_bascule.c src/secours_caster.c src/routes_secours_caster.c src/dns.c src/routes_dns.c src/local_ctl.c src/host.c src/routes_host.c src/routes_sauvegarde.c src/routes_rapport_technique.c src/rapport_technique.c src/routes_resources.c \
           src/markdown.c src/routes_help.c src/notify.c src/alertes_directes.c src/alertes_envois.c src/alertes_envois_db.c src/routes_alertes_envois.c src/ai.c src/frontal.c src/frontal_fond.c \
           src/transform.c src/routes_engine.c src/routes_ssr.c src/sourcetable.c src/antex.c src/routes_survey.c src/watch.c src/position_auto.c src/engine_pur.c \
           src/rover_gw.c src/rover_gga.c src/rover_ws.c src/rover_ws_base.c src/routes_rover_ws.c src/archive.c src/rinex_outils.c src/routes_rover_rinex.c src/ppk.c src/ppk_date.c src/routes_rover_ppk.c src/travaux_fichiers.c src/gz.c src/routes_rinex_portal.c src/securite_demarrage.c \
           src/rover_type.c src/srtm.c src/routes_rovers_mouvement.c src/rover_donnees.c src/routes_rover_donnees.c src/rover_controles.c \
           src/rover_messages.c src/routes_rover_messages.c \
           src/age_corrections.c src/routes_age_corrections.c \
           src/poller_relance.c src/main.c
# Compression gzip des réponses JSON de l'API (propre au hub C, api_gzip.h) ; elle lit Accept-Encoding
# comme les fichiers de Vigie (vigie_entetes.c, lié ici à tout le hub plutôt qu'à la seule interface).
HUB_SRC += src/api_gzip.c src/vigie_entetes.c
# Données des pages Vigie (propres au hub C) : routes src/donnees_*.c, collectes src/collecte_*.c.
HUB_SRC += $(wildcard src/donnees_*.c src/collecte_*.c)
# Vigie du VBS (propre au hub C ; réglage éteint par défaut). Bloc à part, pour ne pas toucher
# aux listes communes.
VBSV_SRC = src/vbs_vigie.c
HUB_SRC += src/vbs_vigie.c src/routes_vbs_vigie.c
# Traces des rovers (propre au hub C ; aucune gardée par défaut, conservation.h).
HUB_SRC += src/routes_traces_rovers.c
# Enregistrement des mesures des bases (propre au hub C : réglage de Vigie, arrêt base par base).
HUB_SRC += src/archive_garde.c src/archive_reglage.c src/routes_archive.c
HUB_SRC += src/disques_hub.c
HUB_HDR  = $(HDR) $(wildcard src/*.h) $(wildcard $(CPORT_DIR)/include/*/*.h) $(B)/gen/rovers_stats_carte.h
HUB_SRC += src/moteurs.c src/moteurs_reglages.c src/moteurs_controle.c src/vbs_plus_read.c src/routes_moteurs.c
HUB_HDR += include/moteurs.h include/moteurs_controle.h include/vbs_plus_read.h
B       = build
# Requête de GET /api/v1/rovers/stats : celle du Rust (src/sql_rust.h) avec la carte de chaleur
# récrite (src/rovers_carte_sql.h), en tableau constant écrit à la construction ; la construction
# s'arrête si le morceau du Rust n'est plus celui attendu.
HUB_SRC += src/rovers_carte_sql.c
CPPFLAGS += -I$(B)/gen
$(B)/rovers-carte-gen: tools/rovers_carte_gen.c src/rovers_carte_sql.c src/rovers_carte_sql.h src/sql_rust.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) -O2 tools/rovers_carte_gen.c src/rovers_carte_sql.c -o $@
$(B)/gen/rovers_stats_carte.h: $(B)/rovers-carte-gen
	@mkdir -p $(B)/gen
	$(B)/rovers-carte-gen > $@.tmp
	mv $@.tmp $@
$(B)/test-rovers-carte-san: tests/test_rovers_carte.c src/rovers_carte_sql.c $(B)/gen/rovers_stats_carte.h src/rovers_carte_sql.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_rovers_carte.c src/rovers_carte_sql.c -o $@
$(B)/test-rovers-carte-vg: tests/test_rovers_carte.c src/rovers_carte_sql.c $(B)/gen/rovers_stats_carte.h src/rovers_carte_sql.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_rovers_carte.c src/rovers_carte_sql.c -o $@
.PHONY: rovers-carte-check rovers-carte-valgrind essai-rovers-carte
rovers-carte-check: $(B)/test-rovers-carte-san
	$(B)/test-rovers-carte-san
rovers-carte-valgrind: $(B)/test-rovers-carte-vg
	$(VG) $(B)/test-rovers-carte-vg
check: rovers-carte-check
valgrind: rovers-carte-valgrind
# Même résultat que la requête du Rust (et que les anciennes formes de donnees_fixe.c et de
# donnees_dispo.c), au bit près, sur une base jetable semée de points en limite de case.
essai-rovers-carte: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rovers_carte.py --c $(B)/mh-backoffice-san
check: essai-rovers-carte
# Carte de densité sur gga_cases (migration 0181, docs/hub-c/densite-rapide.md) : même texte JSON que
# l'ancien calcul sur les points et que le Rust, après migration d'une base remplie, purges,
# effacements, modifications, écritures concurrentes et vidage ; base générée (tools/base_densite.sql).
.PHONY: essai-densite
essai-densite: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_densite.py --c $(B)/mh-backoffice-san

# Dernier relevé du serveur lu par un index (migration 0188), pas en lisant toute la table.
.PHONY: essai-host-metrics-index
essai-host-metrics-index:
	tools/base_jetable.sh $(PYTHON) -I tools/essai_host_metrics_index.py
check: essai-host-metrics-index
check: essai-densite
# Cumuls du trafic (migration 0186, docs/hub-c/vigie-vitesse-criteres.md) : stats/network, concurrent
# et peaks du réseau, même texte JSON que les requêtes d'avant (et que le Rust) après migration d'une
# base remplie, relèves, purges, modifications, écritures concurrentes et vidage.
.PHONY: essai-trafic-cumuls
essai-trafic-cumuls: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_trafic_cumuls.py --c $(B)/mh-backoffice-san
check: essai-trafic-cumuls
# Compression gzip des réponses JSON de l'API (api_gzip.h) : aller-retour exact et conditions.
API_GZIP_TEST_SRC = src/api_gzip.c src/vigie_entetes.c src/resp.c src/buf.c src/text.c src/b64.c src/log.c src/json.c src/http.c src/auth.c
.PHONY: api-gzip-check api-gzip-valgrind
$(B)/test-api-gzip-san: tests/test_api_gzip.c $(API_GZIP_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_api_gzip.c $(API_GZIP_TEST_SRC) -ljansson -lcrypto -largon2 -lz -lm -lpthread -o $@
$(B)/test-api-gzip-vg: tests/test_api_gzip.c $(API_GZIP_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_api_gzip.c $(API_GZIP_TEST_SRC) -ljansson -lcrypto -largon2 -lz -lm -lpthread -o $@
api-gzip-check: $(B)/test-api-gzip-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-api-gzip-san
api-gzip-valgrind: $(B)/test-api-gzip-vg
	$(VG) $(B)/test-api-gzip-vg
check: api-gzip-check
valgrind: api-gzip-valgrind

.PHONY: essai-vbs-supervision
check: essai-vbs-supervision
essai-vbs-supervision: ../../tiers/vbsd/journal.sh ../../tiers/vbsd/purge.sh ../../tiers/vbsd/supervision.sh ../../tiers/vbsd/essais/essai-supervision.sh
	sh ../../tiers/vbsd/essais/essai-supervision.sh

# Lanceur du conteneur vbsd (tiers/vbsd/lanceur.sh) avec un faux moteur : ni Docker ni réseau.
.PHONY: essai-vbs-lanceur
check: essai-vbs-lanceur
essai-vbs-lanceur: ../../tiers/vbsd/journal.sh ../../tiers/vbsd/supervision.sh ../../tiers/vbsd/lanceur.sh ../../tiers/vbsd/essais/essai-lanceur.sh
	sh ../../tiers/vbsd/essais/essai-lanceur.sh

# Durée du journal de vbsd (propre au hub C ; journal.conf lu par le conteneur de vbsd). Bloc à
# part, pour ne pas toucher aux listes communes ; le reste est en fin de fichier.
VBSJ_SRC = src/vbs_journal.c
HUB_SRC += src/vbs_journal.c src/routes_vbs_journal.c
# Interrupteur du VBS (propre au hub C ; réglage en base, VBS_ENABLE comme valeur de départ).
HUB_SRC += src/routes_vbs_actif.c
# Adoption PPP d'une position de référence (propre au hub C, migration 0182) : src/routes_adoption.c.
HUB_SRC += src/routes_adoption.c src/point_reference.c src/ppp.c src/leve_outils.c
# Âges des corrections SSR par constellation (propre au hub C, migration 0183, éteint par défaut) :
# routes et partie pure (src/ssr_ages.c, aussi dans mh-ssr : mk/ssr.mk). Règles : mk/ssr_obs.mk.
HUB_SRC += src/routes_ssr_obs.c src/ssr_ages.c
# Mode démonstration (bases et rovers fictifs dans Vigie, allumé par défaut) : src/demo.h.
DEMO_SRC = src/demo.c src/score_base.c ../../c_port/src/gc_geo.c
HUB_SRC += src/demo.c src/routes_demo.c src/routes_grand_reseau.c
# Essai unitaire de la partie pure (tests/test_demo.c), sous ASan/UBSan et sous valgrind.
.PHONY: demo-unitaire
$(B)/test-demo-san: tests/test_demo.c $(DEMO_SRC) src/demo.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_demo.c $(DEMO_SRC) -ljansson -lm -o $@
$(B)/test-demo-vg: tests/test_demo.c $(DEMO_SRC) src/demo.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -O1 -g tests/test_demo.c $(DEMO_SRC) -ljansson -lm -o $@
demo-unitaire: $(B)/test-demo-san $(B)/test-demo-vg
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-demo-san
	@if command -v valgrind >/dev/null; then valgrind -q --leak-check=full --error-exitcode=1 $(B)/test-demo-vg; \
	  else echo "demo-unitaire : valgrind absent, essai valgrind sauté"; fi
check: demo-unitaire
# Banc de charge du mode démonstration (docs/hub-c/banc-demo-charge.md) : une mesure, pas un essai
# (hors de check). Hub optimisé, base jetable, 127.0.0.1 ; résultats dans BANC_SORTIE.
TAILLES ?= 12,20 10000,100000
BANC_SORTIE ?= $(B)/banc-demo-charge
BANC_DSF ?= 1
.PHONY: banc-demo-charge
banc-demo-charge: $(B)/mh-backoffice
	tools/base_jetable.sh $(PYTHON) -I tools/banc_demo_charge.py --c $(B)/mh-backoffice --tailles "$(TAILLES)" \
	  --sortie $(BANC_SORTIE) --dsf $(BANC_DSF) $(if $(BANC_CAPTURES),--captures $(BANC_CAPTURES))
# Banc du rendu partiel de Vigie (docs/hub-c/rendu-partiel.md) : une mesure, pas un essai (hors de check).
BANC_RENDU_SORTIE ?= $(B)/banc-rendu-partiel
BANC_DUREE ?= 180
.PHONY: banc-rendu-partiel
banc-rendu-partiel: $(B)/mh-backoffice
	tools/base_jetable.sh $(PYTHON) -I tools/banc_rendu_partiel.py --c $(B)/mh-backoffice --tailles "$(or $(TAILLES_RENDU),12,20 2500,20000)" \
	  --sortie $(BANC_RENDU_SORTIE) --duree $(BANC_DUREE) $(if $(BANC_PAGES),--pages $(BANC_PAGES))
# Banc de la carte de densité (docs/hub-c/densite-rapide.md) : une mesure, pas un essai (hors de
# check). AVANT : dépôt construit au commit d'avant (sans la migration 0181).
BANC_DENSITE_SORTIE ?= $(B)/banc-densite
.PHONY: banc-densite
banc-densite: $(B)/mh-backoffice
	@test -n "$(AVANT)" || { echo "banc-densite : AVANT=/chemin/du/depot-avant (docs/hub-c/densite-rapide.md)" >&2; exit 2; }
	tools/base_jetable.sh $(PYTHON) -I tools/banc_densite.py --avant $(AVANT) --apres $(B)/mh-backoffice \
	  --sortie $(BANC_DENSITE_SORTIE)
# VBS fictif du mode démonstration (src/demo_vbs.h) : partie pure, essai tests/test_demo_vbs.c (ASan/UBSan
# et valgrind), qui vérifie aussi que le code du VBS fictif n'ouvre aucun fichier et n'appelle pas vbsd.
DEMO_VBS_SRC = src/demo_vbs.c $(DEMO_SRC)
HUB_SRC += src/demo_vbs.c src/routes_demo_vbs.c
.PHONY: demo-vbs-unitaire
$(B)/test-demo-vbs-san: tests/test_demo_vbs.c $(DEMO_VBS_SRC) src/demo.h src/demo_vbs.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_demo_vbs.c $(DEMO_VBS_SRC) -ljansson -lm -o $@
$(B)/test-demo-vbs-vg: tests/test_demo_vbs.c $(DEMO_VBS_SRC) src/demo.h src/demo_vbs.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -O1 -g tests/test_demo_vbs.c $(DEMO_VBS_SRC) -ljansson -lm -o $@
demo-vbs-unitaire: $(B)/test-demo-vbs-san $(B)/test-demo-vbs-vg
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-demo-vbs-san src
	@if command -v valgrind >/dev/null; then valgrind -q --leak-check=full --error-exitcode=1 $(B)/test-demo-vbs-vg src; \
	  else echo "demo-vbs-unitaire : valgrind absent, essai valgrind sauté"; fi
check: demo-vbs-unitaire
# SSR, Ginan et PPP fictifs du mode démonstration (src/demo_calculs.h) : partie pure, essai
# tests/test_demo_calculs.c (ASan/UBSan et valgrind), qui vérifie aussi que ce code n'ouvre aucun fichier,
# n'appelle ni Ginan ni gnss-ssr et n'écrit rien. Aucune entrée extérieure lue (seule l'heure) : pas de fuzz.
DEMO_CALC_SRC = src/demo_calculs.c $(DEMO_SRC)
HUB_SRC += src/demo_calculs.c src/routes_demo_calculs.c
.PHONY: demo-calculs-unitaire
$(B)/test-demo-calculs-san: tests/test_demo_calculs.c $(DEMO_CALC_SRC) src/demo.h src/demo_calculs.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_demo_calculs.c $(DEMO_CALC_SRC) -ljansson -lm -o $@
$(B)/test-demo-calculs-vg: tests/test_demo_calculs.c $(DEMO_CALC_SRC) src/demo.h src/demo_calculs.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -O1 -g tests/test_demo_calculs.c $(DEMO_CALC_SRC) -ljansson -lm -o $@
demo-calculs-unitaire: $(B)/test-demo-calculs-san $(B)/test-demo-calculs-vg
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-demo-calculs-san src
	@if command -v valgrind >/dev/null; then valgrind -q --leak-check=full --error-exitcode=1 $(B)/test-demo-calculs-vg src; \
	  else echo "demo-calculs-unitaire : valgrind absent, essai valgrind sauté"; fi
check: demo-calculs-unitaire
# Zones de vbsd (propre au hub C ; zones.txt lu par vbsd --zones au démarrage). Le reste en fin de fichier.
VBSZ_SRC = src/vbs_zones.c
HUB_SRC += src/vbs_zones.c src/routes_vbs_zones.c
# Données des bases pour les pages Vigie (propres au hub C) : sources, essais, fuzz.
include bases_vigie.mk
# Interface Vigie (propre au hub C) : fichiers intégrés au programme, GET /vigie/{*name}.
include vigie.mk

.PHONY: essai-inspection-rtcm
check: essai-inspection-rtcm
essai-inspection-rtcm: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_inspection_rtcm.py --c $(B)/mh-backoffice-san

.PHONY: essai-secours-caster essai-rovers-mouvement verif-csp essai-image csp-check essai-premier-mdp essai-ssr-defaut essai-journaux-d4 essai-conservation essai-conservation-paris essai-alertes-envois essai-corps essai-bascule essai-contre-pression verif-integration verif-hub-complet oracle-frontal compare-frontal compare-frontal-service compare-host oracle-tls compare-tls oracle-qc compare-qc compare-qc-service valgrind oracle-markdown compare-markdown markdown-tables oracle-gnss compare-gnss pages pages-check sql-rust sql-rust-check all check fuzz compare oracle clean banc routes routes-check sql-check normes essai-smtp-tls oracle-transform compare-transform compare-transform-service mcp-tools mcp-tools-check compare-mcp banc-controle verif-dir-check essai-retrait-messages essai-age-corrections essai-traces-rovers essai-descripteurs essai-depot-role essai-passerelle-ws essai-appels-sortants essai-fichiers-partages

all: $(B)/mh-sauvegarde $(B)/mh-backoffice $(B)/mh-mcp $(B)/mh-poller $(B)/mh-transform $(B)/mh-hubctl $(B)/mh-qc $(B)/mh-host $(B)/mh-auth-cli $(B)/libmhauth.a

$(B):
	mkdir -p $(B)

$(B)/%.o: src/%.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) -c $< -o $@

$(B)/libmhauth.a: $(B)/auth.o $(B)/b64.o
	ar rcs $@ $^

CLI_SRC = src/vbs.c src/vbs_runtime.c src/fleet.c src/watch.c src/chrono.c src/updates.c src/reports.c src/rovers.c src/query.c ../../c_port/src/gc_geo.c src/qr.c src/mfa.c src/buf.c src/text.c src/mail.c src/log.c src/http.c src/json.c \
          src/castercfg.c src/rovers_comptes.c src/rovers_comptes_db.c src/near_db.c src/near.c src/mapi.c src/db.c src/prive.c src/resp.c src/garde.c src/config.c src/maj_adresse.c
# Comptes des rovers (propres au hub C) : après CLI_SRC, dont ses essais dépendent.
include rovers_comptes.mk
$(B)/mh-auth-cli: tools/mh_auth_cli.c $(CLI_SRC) $(B)/libmhauth.a
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) $(LDHARDEN) $< $(CLI_SRC) $(B)/libmhauth.a $(LIBS) $(HUB_LIBS) -o $@

# Les objets sont liés un à un, JAMAIS par une archive : les gestionnaires de routes sont des
# références « faibles » (routes_table.c), qu'une archive ne ferait pas extraire.
$(B)/mh-backoffice: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(HUB_SRC))) $(VIGIE_UI_OBJ) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@
	@echo $^ > $@.objets

# Même serveur, objets compris (mk/*.mk en ajoute), avec la clé de publication d'essai de
# tests/cle_publication.c (ESSAI_PUBLICATION) : pour scripts/e2e.sh seulement, jamais livré.
$(B)/mh-backoffice-essai: $(B)/mh-backoffice tests/cle_publication.c
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(LDHARDEN) tests/cle_publication.c @$(B)/mh-backoffice.objets $(HUB_LIBS) \
	  -Wl,--wrap=mh_publication_key,--wrap=mh_peer_tunnel -o $@

# Audit de sécurité (P-01) : tête des réponses bornée dans les clients HTTP sortants (mapi.c,
# notify.c, dns.c), contre un faux serveur local hostile. Lié à tout le hub, sauf main.c.
HUB_SANS_MAIN = $(filter-out src/main.c,$(HUB_SRC))
$(B)/test-clients-http-san: tests/test_clients_http.c $(HUB_SANS_MAIN) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_clients_http.c $(HUB_SANS_MAIN) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-clients-http-vg: tests/test_clients_http.c $(HUB_SANS_MAIN) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_clients_http.c $(HUB_SANS_MAIN) $(GNSS_LIB) $(HUB_LIBS) -o $@

# Serveur compilé avec les assainisseurs : c'est lui que le banc compare au Rust.
$(B)/mh-backoffice-san: $(HUB_SRC) $(VIGIE_UI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) tests/cle_publication.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(HUB_SRC) $(VIGIE_UI_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) \
	  tests/cle_publication.c -Wl,--wrap=mh_publication_key,--wrap=mh_peer_tunnel -o $@

# Archives du port C de gnss-codec et gnss-engine.
GNSS_OBJ = $(patsubst $(CPORT_DIR)/%.c,$(B)/gnss/%.o,$(GNSS_SRC))
# Même isolement de VFPv4 que dans c_port/Makefile.
$(B)/gnss/engine/src/cp_fma_arm.o $(B)/gnss-san/engine/src/cp_fma_arm.o: private CPORT_FLAGS += $(if $(filter arm%,$(shell $(CC) -dumpmachine)),-mfpu=vfpv4-d16)
$(B)/gnss/%.o: $(CPORT_DIR)/%.c $(GNSS_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(CPORT_FLAGS) $(HARDEN) $(CFLAGS) -c $< -o $@
$(GNSS_LIB): $(GNSS_OBJ)
	ar rcs $@ $^
$(B)/gnss-san/%.o: $(CPORT_DIR)/%.c $(GNSS_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(CPORT_FLAGS) $(SAN) -c $< -o $@
$(GNSS_LIB_SAN): $(patsubst $(CPORT_DIR)/%.c,$(B)/gnss-san/%.o,$(GNSS_SRC))
	ar rcs $@ $^
$(B)/gnss-fuzz/%.o: $(CPORT_DIR)/%.c $(GNSS_HDR)
	@mkdir -p $(dir $@)
	$(FUZZ_CC) $(CPORT_FLAGS) -g -O1 -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all -c $< -o $@
$(GNSS_LIB_FUZZ): $(patsubst $(CPORT_DIR)/%.c,$(B)/gnss-fuzz/%.o,$(GNSS_SRC))
	ar rcs $@ $^

# mh-poller : tâches de fond (poller.rs), lancé par mh-backoffice (MH_POLLER).
POLLER_SRC = $(SRC) src/buf.c src/http.c src/garde.c src/config.c src/maj_adresse.c src/log.c src/text.c src/resp.c src/json.c \
             src/db.c src/mapi.c src/castercfg.c src/rovers_comptes.c src/rovers_comptes_db.c src/near_db.c src/near_poller.c src/near.c src/prive.c src/comptes.c src/quotas.c src/mail.c src/serde.c src/chrono.c src/reports.c \
             src/poller.c src/poller_main.c src/castreg_muette.c src/fenetres.c src/virtuels.c src/vbs.c src/vbs_runtime.c src/journal.c src/vpn.c src/rovers.c src/query.c src/agent_auth.c src/fleet.c src/fleet_db.c src/watch.c src/watch_db.c src/conservation.c src/conservation_db.c src/notify.c src/alertes_directes.c src/alertes_envois.c src/alertes_envois_db.c src/rover_bases.c src/engine_pur.c src/rover_fond.c src/travaux_fichiers.c src/advice.c src/rover_gw.c $(CPORT_SRC)
POLLER_SRC += $(wildcard src/collecte_*.c)
# Interrupteurs des contrôles automatiques des rovers (propre au hub C, migration 0159).
POLLER_SRC += src/rover_controles.c
# Disques qui portent des données du hub (réserve, disque_reserve.h ; propre au hub C).
POLLER_SRC += src/disques_hub.c
# Contrôle de la diffusion des positions de référence adoptées (propre au hub C, migration 0182) :
# lecture des relais par le client NTRIP (ntrip.c) et décodage des 1005 (libgnss) ; dans mh-poller
# seulement (POLLER_SRC sert aussi à d'autres programmes). Ginan observé (propre au hub C, migration
# 0184, mk/ssr_obs.mk) : lecture du flux de Ginan sur le caster du hub, réglage éteint par défaut.
POLLER_SEUL_SRC = src/point_reference.c src/ppp.c src/leve_outils.c src/adoption_diffusion.c src/adoption_pur.c src/ntrip.c src/ginan_observe.c src/ginan_observe_pur.c src/ssr_ages.c
# Partie pure (lecture de la 1005 d'un flux, tolérance) : essai sous ASan/UBSan et valgrind.
.PHONY: adoption-unitaire adoption-valgrind
$(B)/test-adoption-san: tests/test_adoption.c src/adoption_pur.c src/adoption_diffusion.h $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_adoption.c src/adoption_pur.c $(GNSS_LIB_SAN) -lm -o $@
$(B)/test-adoption-vg: tests/test_adoption.c src/adoption_pur.c src/adoption_diffusion.h $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_adoption.c src/adoption_pur.c $(GNSS_LIB) -lm -o $@
adoption-unitaire: $(B)/test-adoption-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-adoption-san
adoption-valgrind: $(B)/test-adoption-vg
	$(VG) $(B)/test-adoption-vg
check: adoption-unitaire
valgrind: adoption-valgrind
# De bout en bout (critères gelés de docs/hub-c/adoption-ppp-criteres.md) : hub, tâches de fond,
# relais et faux casters sur 127.0.0.1, base PostgreSQL jetable.
.PHONY: essai-adoption-ppp
essai-adoption-ppp: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-transform-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_adoption_ppp.py --c $(B)/mh-backoffice-san \
		--poller $(B)/mh-poller-san --transform $(B)/mh-transform-san --faux-caster $(B)/faux-caster
# Point de la position de référence (repère au sol, ARP, centre de phase) : relais, adoption, RINEX, PPK.
.PHONY: essai-point-reference
essai-point-reference: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-transform-san $(B)/faux-caster $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_point_reference.py --c $(B)/mh-backoffice-san \
		--poller $(B)/mh-poller-san --transform $(B)/mh-transform-san --faux-caster $(B)/faux-caster \
		--gnss $(B)/mh-gnss
# Repère, date et vitesse de la position de référence : mise à niveau, chaque écriture, sauvegarde restaurée.
.PHONY: essai-repere-reference
essai-repere-reference: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_repere_reference.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san
$(B)/gc_%.o: ../../c_port/src/gc_%.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) -c $< -o $@
$(B)/mh-poller: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(POLLER_SRC) $(POLLER_SEUL_SRC))) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@
$(B)/mh-poller-san: $(POLLER_SRC) $(POLLER_SEUL_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(POLLER_SRC) $(POLLER_SEUL_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@

# AC du hub et certificat 8443 (tls.c, tls.rs) : outil de comparaison avec l'oracle (oracle-tls).
TLS_SRC = src/tls.c src/pem.c src/b64.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c src/log.c
$(B)/mh-tls-cli: tools/mh_tls_cli.c $(TLS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_tls_cli.c $(TLS_SRC) -ljansson -lssl -lcrypto -lm -o $@
# mh-host : agent serveur (bin/hub_host.rs) ; relevés de l'hôte (host_agent.c), inventaire du
# stockage (storage_inventory.c), baux de stockage. Rien n'est exécuté sur l'hôte.
HOST_AGENT_LIB = src/host_agent.c src/versions_etiquette.c src/horloge.c src/hostfs.c src/storage_inventory.c src/json.c src/http.c src/buf.c src/text.c
HOST_AGENT_SRC = src/host_main.c $(HOST_AGENT_LIB) src/storage_lease.c src/resp.c src/auth.c src/b64.c src/log.c
$(B)/mh-host: $(patsubst src/%.c,$(B)/%.o,$(HOST_AGENT_SRC))
	$(CC) $(CFLAGS) $(LDHARDEN) $^ -ljansson -largon2 -lssl -lcrypto -lm -o $@
$(B)/mh-host-san: $(HOST_AGENT_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(HOST_AGENT_SRC) -ljansson -largon2 -lssl -lcrypto -lm -o $@

# Surveillance du frontal public (frontal.c, frontal.rs) : outil de comparaison avec l'oracle
# (oracle-frontal), base remplacée par des bouchons qui notent les alertes.
FRONTAL_SRC = src/frontal.c src/http.c src/buf.c src/text.c src/log.c
$(B)/mh-frontal-cli: tools/mh_frontal_cli.c $(FRONTAL_SRC) src/frontal_fond.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_frontal_cli.c $(FRONTAL_SRC) src/frontal_fond.c -ljansson -lssl -lcrypto -lpthread -o $@

# Côté C de la comparaison du contrôle qualité avec l'oracle Rust (oracle-qc) : src/qc.c.
QC_CLI_SRC = src/qc.c src/sky.c src/ephstream.c src/archive.c src/archive_w.c src/archive_garde.c src/gz.c src/chrono.c src/service_probe.c src/ntrip.c src/b64.c src/json.c src/http.c src/buf.c src/text.c $(CPORT_SRC)
$(B)/mh-qc-cli: tools/mh_qc_cli.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_qc_cli.c $(QC_CLI_SRC) $(GNSS_LIB_SAN) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@
# mh-transform : relais transformateur (bin/gnss_transform.rs) ; modules de mh-poller, plus
# les règles (transform.c), le client et la source NTRIP (ntrip.c) et c_port (gnss).
TRANSFORM_SRC = $(filter-out src/poller_main.c src/poller.c,$(POLLER_SRC)) src/transform_main.c src/transform.c src/ntrip.c src/point_reference.c src/ppp.c src/leve_outils.c
$(B)/mh-transform: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(TRANSFORM_SRC))) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@
# Compilé avec les assainisseurs : c'est lui que tools/compare_transform_service.py compare au Rust.
$(B)/mh-transform-san: $(TRANSFORM_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(TRANSFORM_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
# Côté C de la comparaison avec l'oracle Rust du relais (oracle-transform) : règles et
# Transformer sur des flux donnés, horloge donnée.
TRANSFORM_CLI_SRC = src/transform.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c src/engine_pur.c src/sourcetable.c $(CPORT_SRC)
$(B)/mh-transform-cli: tools/mh_transform_cli.c $(TRANSFORM_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_transform_cli.c $(TRANSFORM_CLI_SRC) $(GNSS_LIB_SAN) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@
# mh-mcp : serveur MCP « rtkc » (bin/mcp.rs) ; JSON-RPC sur stdin/stdout, client HTTP(S)
# du hub (mcp_http.c : reqwest + url + serde_json reproduits).
MCP_LIB = src/mcp.c src/mcp_json.c src/mcp_url.c src/mcp_http.c src/buf.c src/http.c src/text.c src/json.c
MCP_SRC = $(MCP_LIB) src/mcp_main.c
$(B)/mh-mcp: $(patsubst src/%.c,$(B)/%.o,$(MCP_SRC))
	$(CC) $(CFLAGS) $(LDHARDEN) $^ -ljansson -lssl -lcrypto -lm -o $@
$(B)/mh-mcp-san: $(MCP_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(MCP_SRC) -ljansson -lssl -lcrypto -lm -o $@
# La table des outils suit bin/mcp.rs du hub Rust, figée avant son retrait
# (tests/reference-rust/mcp-tools), sauf propose et help, corrigés en C (écart voulu : CORRIGES de
# tools/mcp_tools.py, déjà appliqué dans la référence), et reports, retiré du C parce que sa route est
# refusée à un compte IA (écart voulu : RETIRES, référence refigée le 27/12/2026).
mcp-tools-check:
	@$(PYTHON) -I tools/reference_rust.py verifier $(REF_RUST)/mcp-tools >/dev/null
	@cmp -s $(REF_RUST)/mcp-tools/mcp_tools.h src/mcp_tools.h \
	  || { echo "src/mcp_tools.h ne suit plus la table du hub Rust figée ($(REF_RUST)/mcp-tools)"; exit 1; }
	@echo "mcp-tools-check : table des outils identique à celle du Rust figée (propose et help corrigés en C, reports retiré du C)"
# Comparaison en service : mh-mcp contre rtkc-mcp (RUST_MCP), faux hubs sur 127.0.0.1 puis
# vrai back-office Rust (RUST=…, PostgreSQL 16 dans son propre BANC_DIR).
RUST_MCP ?= $(or $(CARGO_TARGET_DIR),../../target)/debug/rtkc-mcp
compare-mcp: $(B)/mh-mcp-san
	@$(call exiger_rust,compare-mcp)
	$(PYTHON) -I tools/compare_mcp.py --rust $(RUST_MCP) --c $(B)/mh-mcp-san --backoffice $(RUST)

# mh-qc : contrôle qualité temps réel (bin/gnss_qc.rs) ; modules de mh-poller (alertes, position),
# plus l'analyse (qc.c, sky.c), le flux d'éphémérides, l'archive, les rovers de contrôle et le
# client et la source NTRIP, et c_port (gnss).
QC_MAIN_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC)) src/qc_main.c src/qc.c src/sky.c src/ephstream.c \
              src/archive.c src/archive_w.c src/archive_log.c src/archive_garde.c src/archive_reglage.c src/gz.c src/service_probe.c src/ntrip.c src/storage_lease.c
$(B)/mh-qc: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(QC_MAIN_SRC))) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@
# Compilé avec les assainisseurs : c'est lui que tools/compare_qc_service.py compare au Rust.
$(B)/mh-qc-san: $(QC_MAIN_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(QC_MAIN_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
# mh-hubctl : outil d'exploitation (bin/hubctl.rs) ; mêmes modules que mh-poller, plus les
# migrations, les contrôleurs locaux (bascule) et les baux de stockage (storage_lease.rs).
HUBCTL_SRC = $(filter-out src/poller_main.c src/poller.c,$(POLLER_SRC)) src/hubctl.c src/storage_lease.c src/migrate.c src/local_ctl.c
$(B)/mh-hubctl: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(HUBCTL_SRC)))
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@
# Compilé avec les assainisseurs : c'est lui que le banc compare au hubctl Rust.
$(B)/mh-hubctl-san: $(HUBCTL_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(HUBCTL_SRC) $(HUB_LIBS) -o $@

# Outil du banc (scelle un secret TOTP comme mfa::seal).
$(B)/mh-outil: tools/mh_outil.c src/mfa.c src/b64.c src/text.c src/buf.c src/mail.c src/log.c src/http.c src/dns.c src/json.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_outil.c src/mfa.c src/b64.c src/text.c src/buf.c src/mail.c src/log.c \
	  src/http.c src/dns.c src/json.c -levent_openssl -lssl -lcrypto -levent -ljansson -lm -o $@

# Chemin TLS réussi de l'envoi SMTP (STARTTLS, smtps), contre un faux serveur chiffré local avec
# une autorité d'essai ; non comparable au Rust (webpki-roots), voir docs/hub-c/suivi.md.
check: essai-smtp-tls
essai-smtp-tls: $(B)/mh-outil
	$(PYTHON) -I tools/essai_smtp_tls.py --outil $(B)/mh-outil

# Outil GNSS du banc (archive et journaux de rover simulés) et côté C de la comparaison avec
# l'oracle Rust des calculs GNSS (oracle-gnss) : assainisseurs compris.
GNSS_TOOL_SRC = src/archive.c src/gz.c src/ppk.c src/ppk_date.c src/json.c src/rinex_outils.c src/rover_gga.c src/buf.c src/http.c src/chrono.c src/text.c src/engine_pur.c src/sourcetable.c src/antex.c $(CPORT_SRC)
$(B)/mh-gnss: tools/mh_gnss.c $(GNSS_TOOL_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_gnss.c $(GNSS_TOOL_SRC) $(GNSS_LIB_SAN) -levent_openssl -levent -lssl -lcrypto -ljansson -lz -lpthread -lm -o $@

# Faux caster du banc (libevent) : API d'administration du caster, boucle locale ; avec
# un 4e argument, faux caster NTRIP (passerelle WebSocket des rovers).
$(B)/faux-caster: tools/faux_caster.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/faux_caster.c -levent -o $@

# Essai P-07 : getaddrinfo lent pour un seul nom (« caster-lent »), chargé par LD_PRELOAD.
$(B)/getaddrinfo-lent.so: tools/getaddrinfo_lent.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -shared -fPIC tools/getaddrinfo_lent.c -ldl -o $@

# Essais unitaires et outil, tous compilés avec les assainisseurs.
$(B)/test-auth-san: tests/test_auth.c $(SRC) $(HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_auth.c $(SRC) $(LIBS) -o $@

$(B)/test-socle-san: tests/test_socle.c $(SRC) $(CORE_SRC) src/mfa.c src/quotas.c src/qr.c src/securite_demarrage.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_socle.c $(SRC) $(CORE_SRC) src/mfa.c src/quotas.c src/qr.c src/securite_demarrage.c \
	  $(LIBS) -lpthread -lm -o $@

$(B)/mh-auth-cli-san: tools/mh_auth_cli.c $(SRC) $(CLI_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_auth_cli.c $(SRC) $(CLI_SRC) $(LIBS) $(HUB_LIBS) -o $@

TEST_POLLER_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC))
$(B)/test-poller-san: tests/test_poller.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_poller.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
# Alerte « hub:qc_stalled » (mh_check_hub_services) : même règle que check_hub_services du Rust,
# sur des tables temporaires d'une base PostgreSQL jetable (tools/base_jetable.sh).
$(B)/test-qc-demarrage-san: tests/test_qc_demarrage.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_qc_demarrage.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
# Points de montage virtuels du caster (virtuels.c, propre au hub C) : lecture de /virtual,
# noms échappés par octet, bornes, 404, requête Basic à un faux caster local.
$(B)/test-virtuels-san: tests/test_virtuels.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_virtuels.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
# Fenêtres de maintenance déclarées (fenetres.c, propre au hub C) : règles, format de la ligne
# (celui de deploy/maintenance-fenetre.sh), ajout sous flock, relecture comme fenetres.py.
FENETRES_TEST_SRC = src/fenetres.c src/buf.c src/text.c src/http.c src/chrono.c
$(B)/test-fenetres-san: tests/test_fenetres.c $(FENETRES_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_fenetres.c $(FENETRES_TEST_SRC) -ljansson -lcrypto -lm -o $@
# Réglages du contrôle de bascule (bascule.c, propre au hub C) : mêmes règles de lecture que
# deploy/bascule/controle-bascule.sh, écriture par renommage, liste des relevés et péremption.
BASCULE_TEST_SRC = src/bascule.c src/buf.c
# État du décideur de bascule du caster (secours_caster.c) : lecture stricte d'un fichier d'un
# autre programme.
SECOURS_CASTER_SRC = src/secours_caster.c
$(B)/test-secours-caster-san: tests/test_secours_caster.c $(SECOURS_CASTER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_secours_caster.c $(SECOURS_CASTER_SRC) -ljansson -o $@
$(B)/test-bascule-san: tests/test_bascule.c $(BASCULE_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bascule.c $(BASCULE_TEST_SRC) -o $@

# Mot de passe généré au premier démarrage (premier_mdp.c, propre au hub C ; audit de conservation,
# décision D5) : fichier privé en 0600, jamais suivi par un lien, effacé sans reste.
$(B)/test-premier-mdp-san: tests/test_premier_mdp.c src/premier_mdp.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_premier_mdp.c src/premier_mdp.c -o $@

# Analyse des adresses de mise à jour (maj_adresse.c, propre au hub C ; étape 1 de
# docs/conception/adresses-liaison-et-mises-a-jour.md). Fonction seule : pas encore liée au hub.
$(B)/test-maj-adresse-san: tests/test_maj_adresse.c src/maj_adresse.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_maj_adresse.c src/maj_adresse.c -o $@

# Courriel (mail.c) : points changés par lettre 0.11.25 et 0.11.26 (MIME-Version, URL SMTP,
# casse des mots-clés de l'EHLO). Parité avec le hub Rust : banc et compare_mail.py.
MAIL_TEST_SRC = src/mail.c src/buf.c src/log.c src/b64.c src/http.c src/text.c
$(B)/test-mail-smtp-san: tests/test_mail_smtp.c $(MAIL_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_mail_smtp.c $(MAIL_TEST_SRC) -levent_openssl -levent -lssl -lcrypto -o $@

# Contrôle qualité (qc.c) : essais de qc.rs repris.
$(B)/test-qc-san: tests/test_qc.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_qc.c $(QC_CLI_SRC) $(GNSS_LIB_SAN) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@
# Lot C : flux d'éphémérides et écriture de l'archive (ephstream.c, archive_w.c).
$(B)/test-archive-san: tests/test_archive.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_archive.c $(QC_CLI_SRC) $(GNSS_LIB_SAN) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@
# Lot D : rovers de contrôle et sondes VBS (service_probe.c), faux caster libevent sur 127.0.0.1.
$(B)/test-service-probe-san: tests/test_service_probe.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_service_probe.c $(QC_CLI_SRC) $(GNSS_LIB_SAN) -ljansson -levent_pthreads -levent -lssl -lcrypto -lz -lm -lpthread -o $@
# Ciel par base et flux dupliqués (sky.c) : essais de sky.rs repris.
$(B)/test-sky-san: tests/test_sky.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_sky.c $(QC_CLI_SRC) $(GNSS_LIB_SAN) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@
# AC du hub et certificat 8443 (tls.c) : essais de tls.rs repris.
# Carte de couverture VBS (ECharts, fonds de carte ; hub C seulement) : liste fermée, empreintes.
CARTE_SRC = src/statics_carte.c src/buf.c src/b64.c src/log.c
$(B)/test-carte-san: tests/test_carte.c $(CARTE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_carte.c $(CARTE_SRC) -ljansson -lcrypto -lm -lpthread -o $@
# Politique de sécurité de contenu (csp.c, propre au hub C, audit F-09) : relevé des pages,
# politique de chaque profil, en-têtes de fin de réponse.
CSP_TEST_SRC = src/csp.c src/resp.c src/buf.c src/text.c src/b64.c src/log.c src/json.c src/http.c src/auth.c
CSP_RELEVE_SRC = src/csp_releve.c
CONSERVATION_SRC = src/conservation.c
# Mouvement, milieu et type deviné des rovers (rover_type.c, propre au hub C).
RTYPE_SRC = src/rover_type.c src/buf.c
$(B)/test-rover-type-san: tests/test_rover_type.c $(RTYPE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_rover_type.c $(RTYPE_SRC) -ljansson -lm -o $@
$(B)/test-rover-type-vg: tests/test_rover_type.c $(RTYPE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_rover_type.c $(RTYPE_SRC) -ljansson -lm -o $@
# Altitude du sol d'après les tuiles SRTM (srtm.c, propre au hub C) ; tests/donnees/srtm : extrait
# d'une vraie tuile (origine dans tests/donnees/srtm/LISEZMOI.md).
SRTM_SRC = src/srtm.c
$(B)/test-srtm-san: tests/test_srtm.c $(SRTM_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_srtm.c $(SRTM_SRC) -lm -o $@
$(B)/test-srtm-vg: tests/test_srtm.c $(SRTM_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_srtm.c $(SRTM_SRC) -lm -o $@
# Retrait d'un message aux rovers (rover_messages.c, propre au hub C) : réglage, texte du retrait.
RMSG_SRC = src/rover_messages.c src/buf.c
$(B)/test-rover-messages-san: tests/test_rover_messages.c $(RMSG_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_rover_messages.c $(RMSG_SRC) -ljansson -o $@
$(B)/test-rover-messages-vg: tests/test_rover_messages.c $(RMSG_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_rover_messages.c $(RMSG_SRC) -ljansson -o $@
# Âge des corrections vu par les rovers (age_corrections.c, propre au hub C) : lecture du réglage.
AGEC_SRC = src/age_corrections.c
$(B)/test-age-corrections-san: tests/test_age_corrections.c $(AGEC_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_age_corrections.c $(AGEC_SRC) -ljansson -o $@
$(B)/test-age-corrections-vg: tests/test_age_corrections.c $(AGEC_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_age_corrections.c $(AGEC_SRC) -ljansson -o $@
$(B)/test-conservation-san: tests/test_conservation.c $(CONSERVATION_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_conservation.c $(CONSERVATION_SRC) -ljansson -o $@
# Historique des envois des notifications d'alerte (alertes_envois.c, propre au hub C).
ENVOIS_SRC = src/alertes_envois.c src/conservation.c
$(B)/test-alertes-envois-san: tests/test_alertes_envois.c $(ENVOIS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_alertes_envois.c $(ENVOIS_SRC) -ljansson -o $@
$(B)/test-csp-releve-san: tests/test_csp_releve.c $(CSP_RELEVE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_csp_releve.c $(CSP_RELEVE_SRC) -ljansson -o $@
$(B)/test-csp-san: tests/test_csp.c $(CSP_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_csp.c $(CSP_TEST_SRC) -ljansson -lcrypto -largon2 -lm -lpthread -o $@
$(B)/test-tls-san: tests/test_tls.c $(TLS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_tls.c $(TLS_SRC) -ljansson -lssl -lcrypto -lm -o $@
# Agent serveur (host_agent.c, storage_inventory.c) : essais de hub_host.rs et storage_inventory.rs.
$(B)/test-host-san: tests/test_host.c $(HOST_AGENT_LIB) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_host.c $(HOST_AGENT_LIB) -ljansson -lcrypto -lm -lpthread -o $@
# Frontal public (frontal.c) : essais de frontal.rs repris (serveur TLS local).
$(B)/test-frontal-san: tests/test_frontal.c $(FRONTAL_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_frontal.c $(FRONTAL_SRC) -ljansson -lssl -lcrypto -lpthread -o $@
# Lecture du corps des sourcetables (sans connexion réseau).
SOURCETABLE_TEST_SRC = tests/test_sourcetable.c src/sourcetable.c src/buf.c src/text.c $(CPORT_DIR)/src/gc_rs.c
$(B)/test-sourcetable-san: $(SOURCETABLE_TEST_SRC) $(HUB_HDR) $(GNSS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) -ffunction-sections -fdata-sections -Wl,--gc-sections $(SOURCETABLE_TEST_SRC) -o $@
check: essai-sourcetable
.PHONY: essai-sourcetable
essai-sourcetable: $(B)/test-sourcetable-san
	ASAN_OPTIONS=$${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1} UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-sourcetable-san
# Règles du relais transformateur (transform.c) : essais de transform.rs repris.
$(B)/test-transform-san: tests/test_transform.c $(TRANSFORM_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_transform.c $(TRANSFORM_CLI_SRC) $(GNSS_LIB_SAN) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@
# hubctl : baux de stockage (vrai dossier), contrôleur local (fausse socket), sortie « pretty »,
# lecture d'un u64 (tests/test_hubctl.c).
HUBCTL_TEST_SRC = src/storage_lease.c src/local_ctl.c src/json.c src/serde.c src/chrono.c src/reports.c src/text.c src/http.c src/buf.c
# Serveur MCP : essais de mcp.rs repris (protocole sans hub, appel vers un faux hub sur
# 127.0.0.1), adresses, JSON, réponses HTTP, redirections.
$(B)/test-mcp-san: tests/test_mcp.c $(MCP_LIB) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_mcp.c $(MCP_LIB) -ljansson -lssl -lcrypto -lm -lpthread -o $@
$(B)/test-hubctl-san: tests/test_hubctl.c $(HUBCTL_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_hubctl.c $(HUBCTL_TEST_SRC) -levent -ljansson -lcrypto -lm -lpthread -o $@

# Correction automatique de la position de référence : moteur de décision (position_auto.c), sur la
# batterie de séries simulées tests/donnees/position_auto_cas.json (générateur : tools/position_auto_cas.py).
PA_SRC = src/position_auto.c src/buf.c ../../c_port/src/gc_geo.c
PA_CAS_JSON = tests/donnees/position_auto_cas.json
$(B)/test-position-auto-san: tests/test_position_auto.c $(PA_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_position_auto.c $(PA_SRC) -ljansson -lm -o $@

# Coffre et vérification des accès DNS (dns.c) contre un faux fournisseur local.
$(B)/test-dns-san: tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/text.c src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/text.c src/http.c \
	  -levent_openssl -levent_pthreads -levent -lssl -lcrypto -ljansson -lpthread -lm -o $@

# Rendu Markdown (src/markdown.c) : essais unitaires et outil de comparaison avec l'oracle.
MD_SRC = src/markdown.c src/text.c src/buf.c
$(B)/test-markdown-san: tests/test_markdown.c $(MD_SRC) src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_markdown.c $(MD_SRC) src/http.c -o $@
$(B)/md-cli-san: tools/md_cli.c $(MD_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/md_cli.c $(MD_SRC) -o $@


# Deux parties, que la CI joue sur deux machines en même temps : les cibles qui se lancent en parallèle,
# puis la suite, dont les essais se jouent l'un après l'autre. « make check » joue tout ;
# « make check SUITE=non » s'arrête avant la suite, « make check-suite » ne joue qu'elle.
check: $(B)/test-alertes-envois-san $(B)/test-srtm-san $(B)/test-rover-type-san $(B)/test-clients-http-san $(B)/test-carte-san $(B)/test-csp-san $(B)/test-csp-releve-san $(B)/test-conservation-san csp-check $(B)/test-virtuels-san $(B)/test-fenetres-san $(B)/test-bascule-san $(B)/test-secours-caster-san $(B)/test-premier-mdp-san $(B)/test-maj-adresse-san $(B)/mh-backoffice-san $(B)/test-auth-san $(B)/test-socle-san $(B)/test-poller-san $(B)/test-dns-san $(B)/test-markdown-san $(B)/test-qc-san $(B)/test-sky-san $(B)/test-archive-san $(B)/test-host-san $(B)/test-service-probe-san $(B)/test-tls-san sql-check sql-rust-check routes-check pages-check verif-dir-check banc-controle $(B)/test-transform-san $(B)/test-hubctl-san $(B)/test-mcp-san mcp-tools-check $(B)/test-frontal-san $(B)/test-position-auto-san vigie-check $(B)/test-rover-messages-san $(B)/test-age-corrections-san $(B)/test-mail-smtp-san $(B)/test-qc-demarrage-san
	$(if $(filter non,$(SUITE)),@echo "check : reste make check-suite",$(MAKE) check-suite)
.PHONY: check-suite
check-suite: $(B)/test-alertes-envois-san $(B)/test-srtm-san $(B)/test-rover-type-san $(B)/test-clients-http-san $(B)/test-carte-san $(B)/test-csp-san $(B)/test-csp-releve-san $(B)/test-conservation-san $(B)/test-virtuels-san $(B)/test-fenetres-san $(B)/test-bascule-san $(B)/test-secours-caster-san $(B)/test-premier-mdp-san $(B)/test-maj-adresse-san $(B)/mh-backoffice-san $(B)/test-auth-san $(B)/test-socle-san $(B)/test-poller-san $(B)/test-dns-san $(B)/test-markdown-san $(B)/test-qc-san $(B)/test-sky-san $(B)/test-archive-san $(B)/test-host-san $(B)/test-service-probe-san $(B)/test-tls-san $(B)/test-transform-san $(B)/test-hubctl-san $(B)/test-mcp-san $(B)/test-frontal-san $(B)/test-position-auto-san $(B)/test-rover-messages-san $(B)/test-age-corrections-san $(B)/test-mail-smtp-san $(B)/test-qc-demarrage-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-carte-san $(HUB_STATIC)
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-csp-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-csp-releve-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-conservation-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-alertes-envois-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-rover-type-san $(HUB_STATIC)/geo
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-srtm-san tests/donnees/srtm
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-rover-messages-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-age-corrections-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-clients-http-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-virtuels-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-fenetres-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-premier-mdp-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-maj-adresse-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-mail-smtp-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-bascule-san ../../deploy/bascule/controle-bascule.sh
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-secours-caster-san
	$(MAKE) essai-bascule
	$(MAKE) essai-secours-caster
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-auth-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-socle-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-poller-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-qc-demarrage-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-dns-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-markdown-san ../../docs/manuel
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-qc-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-sky-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-archive-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-service-probe-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-tls-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-host-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-transform-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-hubctl-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-frontal-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-mcp-san
	$(PYTHON) -I tools/position_auto_cas.py --verifier
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-position-auto-san $(PA_CAS_JSON)
	tools/base_jetable.sh $(PYTHON) -I tools/essai_premier_mdp.py --c $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_banc_redemarrage.py --c $(B)/mh-backoffice-san
	$(MAKE) essai-journaux-d4
	$(MAKE) essai-adoption-ppp
	$(MAKE) essai-point-reference
	$(MAKE) essai-repere-reference
	$(MAKE) essai-conservation
	$(MAKE) essai-conservation-paris
	$(MAKE) essai-alertes-envois
	$(MAKE) essai-bases-vigie
	$(MAKE) essai-rovers-mouvement
	$(MAKE) essai-retrait-messages
	$(MAKE) essai-moderation-caster
	$(MAKE) essai-rover-donnees
	$(MAKE) essai-age-corrections
	$(MAKE) essai-traces-rovers
	$(MAKE) essai-positions-bases
	$(MAKE) test-donnees essai-donnees

# Mêmes essais sous valgrind : compilés sans assainisseurs (-O1 -g), toute erreur et toute fuite
# (--errors-for-leak-kinds=all) font échouer.
VG      = valgrind --leak-check=full --errors-for-leak-kinds=all --error-exitcode=99 -q
VGFLAGS = -O1 -g -DMH_RESERVE_ESSAI
$(B)/test-auth-vg: tests/test_auth.c $(SRC) $(HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_auth.c $(SRC) $(LIBS) -o $@
$(B)/test-socle-vg: tests/test_socle.c $(SRC) $(CORE_SRC) src/mfa.c src/quotas.c src/qr.c src/securite_demarrage.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_socle.c $(SRC) $(CORE_SRC) src/mfa.c src/quotas.c src/qr.c src/securite_demarrage.c \
	  $(LIBS) -lpthread -lm -o $@
$(B)/test-poller-vg: tests/test_poller.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_poller.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
$(B)/test-qc-demarrage-vg: tests/test_qc_demarrage.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_qc_demarrage.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
$(B)/test-virtuels-vg: tests/test_virtuels.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_virtuels.c $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
$(B)/test-premier-mdp-vg: tests/test_premier_mdp.c src/premier_mdp.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_premier_mdp.c src/premier_mdp.c -o $@
$(B)/test-maj-adresse-vg: tests/test_maj_adresse.c src/maj_adresse.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_maj_adresse.c src/maj_adresse.c -o $@
$(B)/test-mail-smtp-vg: tests/test_mail_smtp.c $(MAIL_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_mail_smtp.c $(MAIL_TEST_SRC) -levent_openssl -levent -lssl -lcrypto -o $@
$(B)/test-bascule-vg: tests/test_bascule.c $(BASCULE_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_bascule.c $(BASCULE_TEST_SRC) -o $@
$(B)/test-secours-caster-vg: tests/test_secours_caster.c $(SECOURS_CASTER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_secours_caster.c $(SECOURS_CASTER_SRC) -ljansson -o $@
$(B)/test-fenetres-vg: tests/test_fenetres.c $(FENETRES_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_fenetres.c $(FENETRES_TEST_SRC) -ljansson -lcrypto -lm -o $@
$(B)/test-dns-vg: tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/text.c src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/text.c src/http.c \
	  -levent_openssl -levent_pthreads -levent -lssl -lcrypto -ljansson -lpthread -lm -o $@
$(B)/test-position-auto-vg: tests/test_position_auto.c $(PA_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_position_auto.c $(PA_SRC) -ljansson -lm -o $@
$(B)/test-markdown-vg: tests/test_markdown.c $(MD_SRC) src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_markdown.c $(MD_SRC) src/http.c -o $@
$(B)/test-qc-vg: tests/test_qc.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_qc.c $(QC_CLI_SRC) $(GNSS_LIB) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@
$(B)/test-archive-vg: tests/test_archive.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_archive.c $(QC_CLI_SRC) $(GNSS_LIB) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@
$(B)/test-service-probe-vg: tests/test_service_probe.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_service_probe.c $(QC_CLI_SRC) $(GNSS_LIB) -ljansson -levent_pthreads -levent -lssl -lcrypto -lz -lm -lpthread -o $@
$(B)/test-sky-vg: tests/test_sky.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_sky.c $(QC_CLI_SRC) $(GNSS_LIB) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@

$(B)/test-csp-releve-vg: tests/test_csp_releve.c $(CSP_RELEVE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_csp_releve.c $(CSP_RELEVE_SRC) -ljansson -o $@
$(B)/test-conservation-vg: tests/test_conservation.c $(CONSERVATION_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_conservation.c $(CONSERVATION_SRC) -ljansson -o $@
$(B)/test-alertes-envois-vg: tests/test_alertes_envois.c $(ENVOIS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_alertes_envois.c $(ENVOIS_SRC) -ljansson -o $@
$(B)/test-csp-vg: tests/test_csp.c $(CSP_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_csp.c $(CSP_TEST_SRC) -ljansson -lcrypto -largon2 -lm -lpthread -o $@
$(B)/test-carte-vg: tests/test_carte.c $(CARTE_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_carte.c $(CARTE_SRC) -ljansson -lcrypto -lm -lpthread -o $@
$(B)/test-tls-vg: tests/test_tls.c $(TLS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_tls.c $(TLS_SRC) -ljansson -lssl -lcrypto -lm -o $@
$(B)/test-host-vg: tests/test_host.c $(HOST_AGENT_LIB) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_host.c $(HOST_AGENT_LIB) -ljansson -lcrypto -lm -lpthread -o $@

$(B)/test-transform-vg: tests/test_transform.c $(TRANSFORM_CLI_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_transform.c $(TRANSFORM_CLI_SRC) $(GNSS_LIB) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@

$(B)/test-frontal-vg: tests/test_frontal.c $(FRONTAL_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_frontal.c $(FRONTAL_SRC) -ljansson -lssl -lcrypto -lpthread -o $@

$(B)/test-hubctl-vg: tests/test_hubctl.c $(HUBCTL_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_hubctl.c $(HUBCTL_TEST_SRC) -levent -ljansson -lcrypto -lm -lpthread -o $@

$(B)/test-mcp-vg: tests/test_mcp.c $(MCP_LIB) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_mcp.c $(MCP_LIB) -ljansson -lssl -lcrypto -lm -lpthread -o $@

valgrind: $(B)/test-alertes-envois-vg $(B)/test-srtm-vg $(B)/test-rover-type-vg $(B)/test-clients-http-vg $(B)/test-carte-vg $(B)/test-csp-vg $(B)/test-csp-releve-vg $(B)/test-conservation-vg $(B)/test-virtuels-vg $(B)/test-fenetres-vg $(B)/test-bascule-vg $(B)/test-secours-caster-vg $(B)/test-premier-mdp-vg $(B)/test-maj-adresse-vg $(B)/test-mcp-vg $(B)/test-auth-vg $(B)/test-socle-vg $(B)/test-poller-vg $(B)/test-dns-vg $(B)/test-markdown-vg $(B)/test-qc-vg $(B)/test-sky-vg $(B)/test-archive-vg $(B)/test-host-vg $(B)/test-service-probe-vg $(B)/test-tls-vg $(B)/test-transform-vg $(B)/test-hubctl-vg $(B)/test-frontal-vg $(B)/test-position-auto-vg vigie-valgrind $(B)/test-rover-messages-vg $(B)/test-age-corrections-vg $(B)/test-mail-smtp-vg $(B)/test-qc-demarrage-vg
	$(MAKE) valgrind-donnees
	$(VG) $(B)/test-auth-vg
	$(VG) $(B)/test-socle-vg
	$(VG) $(B)/test-clients-http-vg
	$(VG) $(B)/test-poller-vg
	tools/base_jetable.sh $(VG) $(B)/test-qc-demarrage-vg
	$(VG) $(B)/test-dns-vg
	$(VG) $(B)/test-markdown-vg ../../docs/manuel
	$(VG) $(B)/test-qc-vg
	$(VG) $(B)/test-sky-vg
	$(VG) $(B)/test-archive-vg
	$(VG) $(B)/test-service-probe-vg
	$(VG) $(B)/test-tls-vg
	$(VG) $(B)/test-carte-vg $(HUB_STATIC)
	$(VG) $(B)/test-csp-vg
	$(VG) $(B)/test-csp-releve-vg
	$(VG) $(B)/test-conservation-vg
	$(VG) $(B)/test-alertes-envois-vg
	$(VG) $(B)/test-rover-type-vg $(HUB_STATIC)/geo
	$(VG) $(B)/test-srtm-vg tests/donnees/srtm
	$(VG) $(B)/test-rover-messages-vg
	$(VG) $(B)/test-age-corrections-vg
	$(VG) $(B)/test-virtuels-vg
	$(VG) $(B)/test-fenetres-vg
	$(VG) $(B)/test-premier-mdp-vg
	$(VG) $(B)/test-maj-adresse-vg
	$(VG) $(B)/test-mail-smtp-vg
	$(VG) $(B)/test-bascule-vg ../../deploy/bascule/controle-bascule.sh
	$(VG) $(B)/test-secours-caster-vg
	$(VG) $(B)/test-host-vg
	$(VG) $(B)/test-transform-vg
	$(VG) $(B)/test-hubctl-vg
	$(VG) $(B)/test-frontal-vg
	$(VG) $(B)/test-mcp-vg
	$(VG) $(B)/test-position-auto-vg $(PA_CAS_JSON)

# libFuzzer : jetons JWT, chaînes PHC, divers (mh_auth) ; requête HTTP complète (socle).
# libFuzzer se lie à libstdc++ : clang choisit la plus récente installation de gcc (14 depuis
# gcc-14), qui n'a pas forcément libstdc++ ; on lui désigne celle qui l'a.
FUZZ_GCC_DIR := $(patsubst %/,%,$(dir $(lastword $(sort $(wildcard /usr/lib/gcc/*/*/libstdc++.so)))))
FUZZ_CC = $(CLANG) $(if $(FUZZ_GCC_DIR),--gcc-install-dir=$(FUZZ_GCC_DIR))
FUZZ_TARGETS = fuzz_csp fuzz_csp_releve fuzz_conservation fuzz_jwt fuzz_phc fuzz_misc fuzz_http fuzz_serde fuzz_qr fuzz_mail fuzz_json fuzz_castercfg fuzz_query fuzz_net fuzz_virtuels fuzz_bascule fuzz_secours_caster fuzz_ws fuzz_station fuzz_updates fuzz_fleet fuzz_dns fuzz_hote fuzz_markdown fuzz_rover_ws fuzz_rinex fuzz_rtcm fuzz_vbs fuzz_ai fuzz_engine fuzz_qc fuzz_sky fuzz_archive fuzz_probe fuzz_transform fuzz_hubctl fuzz_host fuzz_tls fuzz_frontal fuzz_mcp fuzz_position_auto fuzz_premier_mdp fuzz_maj_adresse fuzz_securite_demarrage $(VIGIE_FUZZ) fuzz_rover_type fuzz_srtm fuzz_rover_messages fuzz_age_corrections
FUZZ_TARGETS += fuzz_vbs_vigie
FUZZ_TARGETS += fuzz_vigie_entetes
FUZZ_TARGETS += $(RC_FUZZ)
$(B)/fuzz_vbs_vigie: fuzz/fuzz_vbs_vigie.c $(VBSV_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(VBSV_SRC) -ljansson -lpthread -lm -o $@
$(B)/fuzz_conservation: fuzz/fuzz_conservation.c $(CONSERVATION_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(CONSERVATION_SRC) -ljansson -o $@
$(B)/fuzz_srtm: fuzz/fuzz_srtm.c $(SRTM_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SRTM_SRC) -lm -o $@
$(B)/fuzz_rover_type: fuzz/fuzz_rover_type.c $(RTYPE_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(RTYPE_SRC) -ljansson -lm -o $@
$(B)/fuzz_rover_messages: fuzz/fuzz_rover_messages.c $(RMSG_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(RMSG_SRC) -ljansson -o $@
$(B)/fuzz_age_corrections: fuzz/fuzz_age_corrections.c $(AGEC_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(AGEC_SRC) -ljansson -o $@
$(B)/fuzz_csp_releve: fuzz/fuzz_csp_releve.c $(CSP_RELEVE_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(CSP_RELEVE_SRC) -ljansson -o $@
$(B)/fuzz_csp: fuzz/fuzz_csp.c $(CSP_TEST_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(CSP_TEST_SRC) -ljansson -lcrypto -largon2 -lm -lpthread -o $@
$(B)/fuzz_http: fuzz/fuzz_http.c $(SRC) $(CORE_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SRC) $(CORE_SRC) $(LIBS) -o $@
$(B)/fuzz_serde: fuzz/fuzz_serde.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c -ljansson -lcrypto -lm -o $@
$(B)/fuzz_ai: fuzz/fuzz_ai.c src/ai.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c src/resp.c src/log.c src/auth.c src/b64.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/ai.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c src/resp.c src/log.c src/auth.c src/b64.c -ljansson -largon2 -lcrypto -lm -o $@
$(B)/fuzz_qr: fuzz/fuzz_qr.c src/qr.c src/mfa.c $(SRC) $(CORE_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/qr.c src/mfa.c $(SRC) $(CORE_SRC) $(LIBS) -o $@
$(B)/fuzz_mail: fuzz/fuzz_mail.c src/mail.c src/b64.c src/buf.c src/text.c src/log.c src/http.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/mail.c src/b64.c src/buf.c src/text.c src/log.c src/http.c -levent_openssl -lssl -lcrypto -levent -o $@
$(B)/fuzz_json: fuzz/fuzz_json.c src/json.c src/text.c src/buf.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/json.c src/text.c src/buf.c -ljansson -lm -o $@
$(B)/fuzz_castercfg: fuzz/fuzz_castercfg.c $(CLI_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(CLI_SRC) $(SRC) $(LIBS) $(HUB_LIBS) -o $@
$(B)/fuzz_net: fuzz/fuzz_net.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
$(B)/fuzz_virtuels: fuzz/fuzz_virtuels.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
$(B)/fuzz_bascule: fuzz/fuzz_bascule.c $(BASCULE_TEST_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(BASCULE_TEST_SRC) -o $@
$(B)/fuzz_secours_caster: fuzz/fuzz_secours_caster.c $(SECOURS_CASTER_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SECOURS_CASTER_SRC) -ljansson -o $@
$(B)/fuzz_ws: fuzz/fuzz_ws.c src/ws.c src/buf.c src/text.c src/http.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/ws.c src/buf.c src/text.c src/http.c -lcrypto -o $@
# API des stations et appairage (station.c) : lié à tout le hub sauf main.c.
STATION_FUZZ_SRC = $(filter-out src/main.c,$(HUB_SRC))
$(B)/fuzz_station: fuzz/fuzz_station.c $(STATION_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(STATION_FUZZ_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@
UPD_FUZZ_SRC = src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c src/updates.c src/b64.c
$(B)/fuzz_updates: fuzz/fuzz_updates.c $(UPD_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(UPD_FUZZ_SRC) -ljansson -lcrypto -lm -o $@
FLEET_FUZZ_SRC = src/fleet.c src/watch.c src/json.c src/http.c src/buf.c src/text.c
$(B)/fuzz_fleet: fuzz/fuzz_fleet.c $(FLEET_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(FLEET_FUZZ_SRC) -ljansson -lm -o $@
ROVER_WS_FUZZ_SRC = src/ws.c src/rover_gga.c src/buf.c src/http.c src/text.c
$(B)/fuzz_rover_ws: fuzz/fuzz_rover_ws.c $(ROVER_WS_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(ROVER_WS_FUZZ_SRC) $(GNSS_LIB_FUZZ) -lcrypto -lm -o $@
RINEX_FUZZ_SRC = src/archive.c src/ppk.c src/ppk_date.c src/gz.c src/rinex_outils.c src/serde.c src/chrono.c src/reports.c src/json.c src/http.c src/buf.c src/text.c $(CPORT_SRC)
$(B)/fuzz_rinex: fuzz/fuzz_rinex.c $(RINEX_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(RINEX_FUZZ_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lz -lm -o $@
ENGINE_FUZZ_SRC = src/sourcetable.c src/engine_pur.c src/text.c src/buf.c src/http.c $(CPORT_SRC)
$(B)/fuzz_engine: fuzz/fuzz_engine.c $(ENGINE_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(ENGINE_FUZZ_SRC) $(GNSS_LIB_FUZZ) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@
HOTE_FUZZ_SRC = src/host.c src/local_ctl.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c
# GET /api/v1/host : champs propres au C seulement avec « detail=c » (tests/test_host_detail.c).
$(B)/test-host-detail-san: tests/test_host_detail.c $(HOTE_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_host_detail.c $(HOTE_FUZZ_SRC) -levent -ljansson -lcrypto -lm -o $@
$(B)/test-host-detail-vg: tests/test_host_detail.c $(HOTE_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_host_detail.c $(HOTE_FUZZ_SRC) -levent -ljansson -lcrypto -lm -o $@
.PHONY: host-detail-check host-detail-valgrind
check: host-detail-check
valgrind: host-detail-valgrind
host-detail-check: $(B)/test-host-detail-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-host-detail-san
host-detail-valgrind: $(B)/test-host-detail-vg
	$(VG) $(B)/test-host-detail-vg
$(B)/fuzz_hote: fuzz/fuzz_hote.c $(HOTE_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(HOTE_FUZZ_SRC) -levent -ljansson -lcrypto -lm -o $@
DNS_FUZZ_SRC = src/dns.c src/json.c src/b64.c src/buf.c src/text.c src/http.c
$(B)/fuzz_dns: fuzz/fuzz_dns.c $(DNS_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(DNS_FUZZ_SRC) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@
# Lot C : inspection d'un flux (réponse NTRIP, tramage, décodage complet de c_port) et VBS
# (sortie de vbsd, generator, document de coordonnées, grille de couverture).
RTCM_FUZZ_SRC = src/ntrip.c src/rtcm_inspect.c src/json.c src/buf.c src/http.c src/text.c src/b64.c ../../c_port/src/gc_rtcm_full.c
$(B)/fuzz_rtcm: fuzz/fuzz_rtcm.c $(RTCM_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(RTCM_FUZZ_SRC) -levent -lssl -ljansson -lcrypto -lm -o $@
$(B)/fuzz_vbs: fuzz/fuzz_vbs.c $(STATION_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(STATION_FUZZ_SRC) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@
# Contrôle qualité : flux d'une base (Framer, MSM, 1005, 1033) et fenêtres.
QC_FUZZ_SRC = src/qc.c src/sky.c src/json.c src/http.c src/buf.c src/text.c ../../c_port/src/gc_geo.c
$(B)/fuzz_qc: fuzz/fuzz_qc.c $(QC_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(QC_FUZZ_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lm -o $@
# Lot D : rovers de contrôle et sondes VBS (service_probe.c).
PROBE_FUZZ_SRC = src/service_probe.c src/qc.c src/ntrip.c src/b64.c src/json.c src/http.c src/buf.c src/text.c ../../c_port/src/gc_geo.c
$(B)/fuzz_probe: fuzz/fuzz_probe.c $(PROBE_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PROBE_FUZZ_SRC) $(GNSS_LIB_FUZZ) -ljansson -levent -lssl -lcrypto -lm -lpthread -o $@
# Lot C : flux d'éphémérides et écriture de l'archive (ephstream.c, archive_w.c).
ARCH_FUZZ_SRC = src/ephstream.c src/archive.c src/archive_w.c src/archive_garde.c src/gz.c src/chrono.c src/json.c src/http.c src/buf.c src/text.c ../../c_port/src/gc_geo.c
$(B)/fuzz_archive: fuzz/fuzz_archive.c $(ARCH_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(ARCH_FUZZ_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lz -lm -lpthread -o $@
# Ciel par base (sky.c) : deux analyseurs, éphémérides communes, DuplicateWatch.
$(B)/fuzz_sky: fuzz/fuzz_sky.c $(QC_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(QC_FUZZ_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lm -lpthread -o $@
# Relais transformateur : règles (jsonb), flux de la source (Framer + Transformer), grille du géoïde.
TRANSFORM_FUZZ_SRC = src/transform.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c ../../c_port/src/gc_geo.c
$(B)/fuzz_transform: fuzz/fuzz_transform.c $(TRANSFORM_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(TRANSFORM_FUZZ_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lm -o $@
# hubctl : identifiants des baux (RTKC_STORAGE_DATASETS, ancien nom RTKC_STORAGE_DATASETS), réponse du contrôleur local relue
# puis écrite « pretty », rapport de redondance relu puis remis en forme (FAILOVER_STATUS_FILE).
$(B)/fuzz_hubctl: fuzz/fuzz_hubctl.c $(HUBCTL_TEST_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(HUBCTL_TEST_SRC) -levent -ljansson -lcrypto -lm -o $@
# Serveur MCP : lignes JSON-RPC (sans hub), réponses HTTP du hub, adresses, JSON relu et réécrit.
$(B)/fuzz_mcp: fuzz/fuzz_mcp.c $(MCP_LIB) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(MCP_LIB) -ljansson -lssl -lcrypto -lm -o $@
# AC du hub (tls.c, pem.c) : PEM, base64, clés, lots JSON et adresses sur un vrai dossier.
$(B)/fuzz_tls: fuzz/fuzz_tls.c $(TLS_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(TLS_SRC) -ljansson -lssl -lcrypto -lm -o $@
# Agent serveur : ce qui vient de l'extérieur (fichiers de /proc et /sys, réponses de Docker,
# rapport SMART de l'hôte, sortie de smartctl).
$(B)/fuzz_host: fuzz/fuzz_host.c $(HOST_AGENT_LIB) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(HOST_AGENT_LIB) -ljansson -lcrypto -lm -o $@
# Frontal public (frontal.c) : octets reçus du frontal (deframer de rustls, par morceaux et d'un
# bloc), certificat et nom distinctif DER, adresse HUB_FRONTAL_CHECK.
$(B)/fuzz_frontal: fuzz/fuzz_frontal.c $(FRONTAL_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(FRONTAL_SRC) -ljansson -lssl -lcrypto -lpthread -o $@
# Moteur de la correction automatique de la position de référence : réglages, contexte et points
# quelconques (réels non finis compris).
$(B)/fuzz_position_auto: fuzz/fuzz_position_auto.c $(PA_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(PA_SRC) -lm -o $@
$(B)/fuzz_markdown: fuzz/fuzz_markdown.c $(MD_SRC) src/http.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(MD_SRC) src/http.c -o $@
$(B)/fuzz_premier_mdp: fuzz/fuzz_premier_mdp.c src/premier_mdp.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/premier_mdp.c -o $@
$(B)/fuzz_maj_adresse: fuzz/fuzz_maj_adresse.c src/maj_adresse.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/maj_adresse.c -o $@
$(B)/fuzz_query: fuzz/fuzz_query.c src/query.c $(SRC) $(CORE_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/query.c $(SRC) $(CORE_SRC) $(LIBS) -lm -o $@
# Lecture de HUB_PUBLISHED_ADMIN (alertes de sécurité du démarrage).
SECDEM_SRC = src/securite_demarrage.c src/auth.c src/b64.c src/text.c src/http.c src/buf.c
$(B)/fuzz_securite_demarrage: fuzz/fuzz_securite_demarrage.c $(SECDEM_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SECDEM_SRC) $(LIBS) -o $@
$(B)/%: fuzz/%.c $(SRC) $(HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(SRC) $(LIBS) -o $@

# Données des pages Vigie (propres au hub C) : un essai unitaire (tests/test_donnees_<x>.c), une
# cible de fuzz (fuzz/fuzz_donnees_<x>.c) et un essai de bout en bout sur une base jetable
# (tools/essai_donnees_<x>.py) par chantier, sur les fichiers sans base (src/donnees_<x>_params.c).
DONNEES_LIB = $(wildcard src/donnees_*_params.c src/collecte_noms.c) src/query.c $(SRC) $(CORE_SRC)
DONNEES_TESTS = $(patsubst tests/test_donnees_%.c,%,$(wildcard tests/test_donnees_*.c))
FUZZ_DONNEES = $(patsubst fuzz/%.c,%,$(wildcard fuzz/fuzz_donnees_*.c))
FUZZ_TARGETS += $(FUZZ_DONNEES)
$(B)/test-donnees-%-san: tests/test_donnees_%.c $(DONNEES_LIB) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(DONNEES_LIB) $(LIBS) -lpthread -lm -o $@
$(B)/test-donnees-%-vg: tests/test_donnees_%.c $(DONNEES_LIB) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< $(DONNEES_LIB) $(LIBS) -lpthread -lm -o $@
$(B)/fuzz_donnees_%: fuzz/fuzz_donnees_%.c $(DONNEES_LIB) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(DONNEES_LIB) $(LIBS) -lpthread -lm -o $@
.PHONY: test-donnees valgrind-donnees essai-donnees fuzz-donnees
test-donnees: $(foreach t,$(DONNEES_TESTS),$(B)/test-donnees-$(t)-san)
	@set -e; for t in $^; do ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $$t; done
valgrind-donnees: $(foreach t,$(DONNEES_TESTS),$(B)/test-donnees-$(t)-vg)
	@set -e; for t in $^; do $(VG) $$t; done
essai-donnees: $(B)/mh-backoffice-san $(B)/mh-hubctl-san $(B)/mh-poller-san $(B)/mh-qc-san $(B)/faux-caster
	@set -e; for f in $(sort $(wildcard tools/essai_donnees_*.py)); do \
	  tools/base_jetable.sh $(PYTHON) -I $$f --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san --poller $(B)/mh-poller-san; \
	done
fuzz-donnees: $(addprefix $(B)/,$(FUZZ_DONNEES))
	@sh tools/fuzz_boucle.sh $(B) $(FUZZ_SECONDS) $(FUZZ_DONNEES)

fuzz: $(addprefix $(B)/,$(FUZZ_TARGETS))
	@sh tools/fuzz_boucle.sh $(B) $(FUZZ_SECONDS) $(FUZZ_TARGETS)

# Octets reçus d'un caster ou déposés par un utilisateur, lancés en CI (.github/workflows/fuzz.yml) :
# réponse NTRIP et trames RTCM inspectées, sourcetable et ANTEX, journaux et archives, transformation.
FUZZ_FLUX = fuzz_rtcm fuzz_engine fuzz_rinex fuzz_transform
.PHONY: fuzz-flux
fuzz-flux: $(addprefix $(B)/,$(FUZZ_FLUX))
	@for t in $(FUZZ_FLUX); do \
	  mkdir -p fuzz/corpus/$$t; \
	  echo "== $$t ($(FUZZ_SECONDS) s)"; \
	  $(B)/$$t -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	    -artifact_prefix=$(B)/$$t- -print_final_stats=1 $$([ -f fuzz/seeds/$$t.dict ] && echo -dict=fuzz/seeds/$$t.dict) fuzz/corpus/$$t fuzz/seeds/$$t 2>&1 | \
	    grep -E 'stat::number_of_executed_units|ERROR|SUMMARY|Done' ; \
	  test $${PIPESTATUS[0]} -eq 0 || exit 1; \
	done

compare: $(B)/mh-auth-cli-san
	$(PYTHON) -I tools/compare.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san \
	  --corpus fuzz/corpus/fuzz_jwt --corpus-phc fuzz/corpus/fuzz_phc
	$(PYTHON) -I tools/compare_mfa.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san \
	  --corpus fuzz/corpus/fuzz_qr
	$(PYTHON) -I tools/compare_mail.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san
	$(PYTHON) -I tools/compare_json.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san
	$(PYTHON) -I tools/compare_castercfg.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san
	$(PYTHON) -I tools/compare_rovers.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san
	$(PYTHON) -I tools/compare_updates.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san
	$(PYTHON) -I tools/compare_reports.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san
	$(PYTHON) -I tools/compare_watch.py --oracle $(ORACLE) --c $(B)/mh-auth-cli-san

oracle:
	@$(call exiger_rust,oracle)
	cd oracle && cargo build --offline --locked --release

# Oracle du rendu Markdown : pulldown-cmark à la version du Cargo.lock racine (oracle-markdown/).
oracle-markdown:
	cd oracle-markdown && cargo build --offline --locked --release

# Différentiel : le manuel réel puis MD_DOCS documents aléatoires (graine MD_GRAINE), 0 écart attendu.
compare-markdown: $(B)/md-cli-san
	$(PYTHON) -I tools/compare_markdown.py --oracle $(MD_ORACLE) --c $(B)/md-cli-san \
	  --manuel ../../docs/manuel --n $(MD_DOCS) --graine $(MD_GRAINE)

# Tables du rendu Markdown : sources de pulldown-cmark (PULLDOWN_SRC) et repliement d'unicase
# (sortie de l'oracle).
markdown-tables:
	$(MD_ORACLE) fold > $(B)/fold.txt
	$(PYTHON) -I tools/markdown_tables.py $(PULLDOWN_SRC) $(B)/fold.txt > src/md_tables.h

# Oracle de l'AC du hub (oracle-tls/ : crates/hub/src/tls.rs compilé tel quel avec rcgen, pem,
# ring, x509-parser et serde_json aux versions du hub) et comparaison : scénarios de dossiers,
# reprise croisée, corpus de clés, TLS_PEM PEM/base64 tirés au hasard (graine TLS_GRAINE),
# dossiers sous TLS_TMP (sur disque).
TLS_ORACLE ?= $(or $(CARGO_TARGET_DIR),oracle-tls/target)/release/hub-tls-oracle
TLS_PEM ?= 20000
TLS_GRAINE ?= 2026
TLS_TMP ?= $(or $(TMPDIR),/tmp)
oracle-tls:
	@$(call exiger_rust,oracle-tls)
	cd oracle-tls && cargo build --release --offline --locked

# Frontal public : oracle (oracle-frontal/, le vrai frontal.rs) et comparaison commande par commande
# (faux frontaux TLS et bruts sur 127.0.0.1 ; FRONTAL_N cas de verdict, FRONTAL_N/2 certificats).
FRONTAL_ORACLE ?= $(or $(CARGO_TARGET_DIR),oracle-frontal/target)/release/hub-frontal-oracle
FRONTAL_N ?= 4000
oracle-frontal:
	@$(call exiger_rust,oracle-frontal)
	cd oracle-frontal && cargo build --release --offline --locked
compare-frontal: $(B)/mh-frontal-cli
	$(PYTHON) -I tools/compare_frontal.py --oracle $(FRONTAL_ORACLE) --c $(B)/mh-frontal-cli --n $(FRONTAL_N)
# En service : hub Rust et hub C côte à côte (PostgreSQL du banc), faux frontaux à scénario ;
# environ 66 minutes (passages à 5, 20, 35, 50 et 65 minutes, comme le Rust).
compare-frontal-service: $(B)/mh-backoffice-san
	$(PYTHON) -I tools/compare_frontal_service.py --rust $(RUST) --c $(B)/mh-backoffice-san

compare-tls: $(B)/mh-tls-cli
	$(PYTHON) -I tools/compare_tls.py --oracle $(TLS_ORACLE) --c $(B)/mh-tls-cli --n $(TLS_PEM) \
	  --graine $(TLS_GRAINE) --tmp $(TLS_TMP)
# Agent serveur en service : mh-host contre hub-host (RUST_HOST=binaire Rust), faux fichiers de
# l'hôte, fausse socket Docker et faux back-office sur 127.0.0.1 (rien n'est fait sur l'hôte).
RUST_HOST ?= $(or $(CARGO_TARGET_DIR),../../target)/release/hub-host
compare-host: $(B)/mh-host-san
	$(PYTHON) -I tools/compare_host.py --rust $(RUST_HOST) --c $(B)/mh-host-san

# Oracle du contrôle qualité (oracle-qc/) et comparaison au bit près : QC_CAS cas de qc.rs (lot A),
# QC_CIEL cas de sky.rs sur des flux simulés par mh-gnss et QC_DOUBLONS suites de DuplicateWatch
# (lot B).
QC_ORACLE ?= $(or $(CARGO_TARGET_DIR),oracle-qc/target)/release/hub-qc-oracle
QC_CAS ?= 30000
QC_CIEL ?= 500
QC_DOUBLONS ?= 10000
# Lot C : QC_EPH flux d'éphémérides (EphStore) et QC_ARCHIVE arbres d'archive (Archiver, purge,
# compress_closed), créés sous QC_TMP (sur disque).
QC_EPH ?= 20000
QC_ARCHIVE ?= 2000
QC_TMP ?= $(or $(TMPDIR),/tmp)
# Lot D : QC_SONDE cas purs des rovers de contrôle et des sondes VBS, QC_MESURE cycles de mesure
# contre un faux caster sur 127.0.0.1 (en clair et TLS).
QC_SONDE ?= 20000
QC_MESURE ?= 300
oracle-qc:
	@$(call exiger_rust,oracle-qc)
	cd oracle-qc && cargo build --release --offline --locked

compare-qc: $(B)/mh-qc-cli $(B)/mh-gnss
	$(PYTHON) -I tools/compare_qc.py --oracle $(QC_ORACLE) --c $(B)/mh-qc-cli --n $(QC_CAS) \
	  --mh-gnss $(B)/mh-gnss --ciel $(QC_CIEL) --doublons $(QC_DOUBLONS) \
	  --eph $(QC_EPH) --archive $(QC_ARCHIVE) --sonde $(QC_SONDE) --mesure $(QC_MESURE) --tmp $(QC_TMP)

# Oracle du relais transformateur (oracle-transform/) et comparaison au bit près (TR_CAS cas).
TR_ORACLE ?= $(or $(CARGO_TARGET_DIR),oracle-transform/target)/release/hub-transform-oracle
TR_CAS ?= 40000
oracle-transform:
	@$(call exiger_rust,oracle-transform)
	cd oracle-transform && cargo build --release --offline --locked

compare-transform: $(B)/mh-transform-cli
	$(PYTHON) -I tools/compare_transform.py --oracle $(TR_ORACLE) --c $(B)/mh-transform-cli --n $(TR_CAS)
# Oracle du relais figé (docs/hub-c/sortie-du-rust.md) : compare-transform-figer (Rust présent) fait
# passer compare-transform par tools/oracle_fige.py, qui enregistre chaque échange avec
# hub-transform-oracle dans $(REF_RUST)/oracle-transform ; compare-transform-fige (make check) rejoue
# les mêmes cas (TR_CAS, même graine) contre ces enregistrements, sans le Rust : une ligne qui n'est
# pas celle de l'enregistrement fait échouer la comparaison. compare_transform.py lance l'oracle
# avec un environnement vide : un petit lanceur (build/) lui donne le dossier des enregistrements.
TR_FIGE = $(abspath $(REF_RUST))/oracle-transform
DIESE := \#
lanceur_fige = printf '%s\nexec env ORACLE_FIGE=%s ORACLE_FIGE_NOM=$(2) %s %s -I %s "$$@"\n' '$(DIESE)!/bin/sh' '$(1)' \
	'$(if $(3),ORACLE_FIGE_VRAI=$(3))' "$$(command -v $(PYTHON))" '$(CURDIR)/tools/oracle_fige.py' > $(4) && chmod +x $(4)
.PHONY: compare-transform-fige compare-transform-figer
check: compare-transform-fige
compare-transform-fige: $(B)/mh-transform-cli
	@$(call lanceur_fige,$(TR_FIGE)/compare-transform,hub-transform-oracle,,$(B)/oracle-transform-fige)
	$(PYTHON) -I tools/compare_transform.py --oracle $(B)/oracle-transform-fige --c $(B)/mh-transform-cli --n $(TR_CAS)
compare-transform-figer: $(B)/mh-transform-cli
	@$(call exiger_rust,$@)
	$(MAKE) oracle-transform
	rm -rf $(TR_FIGE)
	@$(call lanceur_fige,$(TR_FIGE)/compare-transform,hub-transform-oracle,$(abspath $(TR_ORACLE)) ORACLE_FIGE_EMPREINTES=1,$(B)/oracle-transform-figer)
	$(PYTHON) -I tools/compare_transform.py --oracle $(B)/oracle-transform-figer --c $(B)/mh-transform-cli --n $(TR_CAS)
	$(PYTHON) -I tools/reference_rust.py lisez-moi $(TR_FIGE) \
	  --commande "make -C c/rtkc-hub compare-transform-figer" --commit "$$(git rev-parse HEAD)" \
	  --note "Échanges de compare-transform (TR_CAS=$(TR_CAS), graine 2026 de tools/compare_transform.py) avec hub-transform-oracle (oracle-transform/), lignes reçues gardées par leur empreinte SHA-256 (ORACLE_FIGE_EMPREINTES), réponses entières ; rejoués par tools/oracle_fige.py (make compare-transform-fige)."

# Relais en service contre gnss-transform (RUST_TRANSFORM=binaire Rust), banc préparé (banc.py preparer).
RUST_TRANSFORM ?= $(or $(CARGO_TARGET_DIR),../../target)/debug/gnss-transform
compare-transform-service: $(B)/mh-transform-san
	$(PYTHON) -I tools/compare_transform_service.py --rust $(RUST_TRANSFORM) --c $(B)/mh-transform-san

# mh-qc en service contre gnss-qc (RUST_QC=binaire Rust), banc préparé (banc.py preparer).
RUST_QC ?= $(or $(CARGO_TARGET_DIR),../../target)/release/gnss-qc
compare-qc-service: $(B)/mh-qc-san $(B)/mh-gnss
	$(PYTHON) -I tools/compare_qc_service.py --rust $(RUST_QC) --c $(B)/mh-qc-san --mh-gnss $(B)/mh-gnss --tmp $(QC_TMP)

oracle-gnss:
	@$(call exiger_rust,oracle-gnss)
	cd oracle-gnss && cargo build --release --offline --locked

compare-gnss: $(B)/mh-gnss
	$(PYTHON) -I tools/compare_gnss.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss
.PHONY: essai-qualite-gnss
check: essai-qualite-gnss
essai-qualite-gnss:
	cd tools/qualite_gnss && $(PYTHON) -B test_analyse_gnss.py

# Les cibles demandées à make par les flux de la CI existent (make -n, rien n'est construit).
.PHONY: essai-cibles-flux
check: essai-cibles-flux
essai-cibles-flux:
	$(PYTHON) -I tools/essai_cibles_flux.py

# Ce que les essais avec une vraie Station attendent de sa page (tools/appairage_station.py), sans Station.
.PHONY: essai-appairage-attente
check: essai-appairage-attente
essai-appairage-attente:
	$(PYTHON) -I tools/essai_appairage_attente.py

# Témoin de transport RTCM (../../scripts/temoin_rtcm) : comparaison de deux captures, sans
# réseau ni caster. reception.py, decoupage.py et ../../scripts/essai-transport-local.py
# demandent un caster construit et se lancent à la main (README du dossier).
.PHONY: essai-temoin-rtcm
check: essai-temoin-rtcm
essai-temoin-rtcm:
	cd ../../scripts/temoin_rtcm && $(PYTHON) -B test_temoin.py

# Oracle GNSS figé pour compare-gnss (même mécanisme que compare-transform-fige) : RINEX, gzip,
# Hatanaka, GGA, PPK, moteur, fichiers produits ; ce que l'oracle écrit dans le dossier de sortie est
# enregistré avec sa réponse et réécrit au rejeu, puis comparé au C par compare_gnss.py.
GNSS_FIGE = $(abspath $(REF_RUST))/oracle-gnss-compare
.PHONY: compare-gnss-fige compare-gnss-figer
check: compare-gnss-fige
compare-gnss-fige: $(B)/mh-gnss
	@$(call lanceur_fige,$(GNSS_FIGE)/compare-gnss,hub-gnss-oracle,,$(B)/oracle-gnss-fige)
	$(PYTHON) -I tools/compare_gnss.py --oracle $(B)/oracle-gnss-fige --c $(B)/mh-gnss
compare-gnss-figer: $(B)/mh-gnss
	@$(call exiger_rust,$@)
	$(MAKE) oracle-gnss
	rm -rf $(GNSS_FIGE)
	@$(call lanceur_fige,$(GNSS_FIGE)/compare-gnss,hub-gnss-oracle,$(abspath $(ORACLE_GNSS)) ORACLE_FIGE_EMPREINTES=1,$(B)/oracle-gnss-figer)
	$(PYTHON) -I tools/compare_gnss.py --oracle $(B)/oracle-gnss-figer --c $(B)/mh-gnss
	$(PYTHON) -I tools/reference_rust.py lisez-moi $(GNSS_FIGE) \
	  --commande "make -C c/rtkc-hub compare-gnss-figer" --commit "$$(git rev-parse HEAD)" \
	  --note "Échanges de compare-gnss (graine 20261120, 20000 GGA, 20000 tirages du moteur de tools/compare_gnss.py) avec hub-gnss-oracle (oracle-gnss/) et ce qu'il écrit, lignes reçues gardées par leur empreinte SHA-256 (ORACLE_FIGE_EMPREINTES), réponses entières ; rejoués par tools/oracle_fige.py (make compare-gnss-fige)."

# Contrôle du banc lui-même, sans hub ni base : la comparaison de la table traffic (cumul des
# minutes du scénario) ne voit pas d'écart dans un simple changement de minute, et en voit
# toujours un quand un compteur est faussé d'un côté.
banc-controle:
	$(PYTHON) -I banc/essai_cumul.py
	$(PYTHON) -I banc/essai_d4.py
	$(PYTHON) -I banc/essai_conservation_banc.py
	$(PYTHON) -I banc/essai_port_ferme.py
	$(PYTHON) -I banc/essai_attendre_pause.py
	$(PYTHON) -I banc/essai_ecarts_c.py
	$(PYTHON) -I banc/essai_copie_publique.py

# Faux contrôleur local (une connexion par fil, arrêt qui termine ses fils : appels perdus de
# l'étape 5) et horloge du passage (libfaketime). Demande libfaketime, comme le banc figé.
.PHONY: banc-faux-controle
banc-faux-controle:
	$(PYTHON) -I banc/essai_faux_controle.py

# Banc de comparaison : le hub C compilé avec les assainisseurs contre le hub Rust.
# Sortie du Rust, étape 5 (docs/hub-c/sortie-du-rust.md) : le hub Rust a joué chaque scénario seul
# et ses relevés sont figés dans tests/reference-rust/banc (banc-figer) ; make banc fait rejouer
# les mêmes scénarios au hub C seul, contre cette référence, sans le Rust. Tant que le Rust est dans
# le dépôt : banc-rust compare encore les deux hubs pas à pas, banc-temoin rejoue la référence avec
# le hub Rust (contrôle des masques : 0 écart attendu), banc-figer refait le gel.
BANC_DEPS = banc-controle banc-faux-controle $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san $(B)/mh-outil $(B)/faux-caster $(B)/mh-gnss
BANC_PREPARER = $(PYTHON) -I banc/banc.py preparer $(if $(filter rust,$(BANC_MODELE)),--rust $(RUST))
.PHONY: banc-rust banc-figer banc-temoin
banc: $(BANC_DEPS)
	$(BANC_PREPARER)
	BANC_ORACLE=$(wildcard $(ORACLE)) $(PYTHON) -I banc/banc.py rejouer --cote c --hub $(B)/mh-backoffice-san --reference $(REF_RUST)/banc $(SCENARIOS)
banc-rust: $(BANC_DEPS)
	@$(call exiger_rust,banc-rust)
	$(BANC_PREPARER)
	BANC_ORACLE=$(wildcard $(ORACLE)) $(PYTHON) -I banc/banc.py comparer --rust $(RUST) --c $(B)/mh-backoffice-san $(SCENARIOS)
banc-temoin: $(BANC_DEPS)
	@$(call exiger_rust,banc-temoin)
	$(BANC_PREPARER)
	BANC_ORACLE=$(wildcard $(ORACLE)) $(PYTHON) -I banc/banc.py rejouer --cote rust --hub $(RUST) --reference $(REF_RUST)/banc $(SCENARIOS)
banc-figer: $(BANC_DEPS)
	@$(call exiger_rust,banc-figer)
	$(BANC_PREPARER)
	BANC_ORACLE=$(wildcard $(ORACLE)) $(PYTHON) -I banc/banc.py enregistrer --rust $(RUST) --reference $(REF_RUST)/banc \
	  --commit "$$(git rev-parse HEAD)" --commande "make banc-figer RUST=…/target/debug/backoffice" $(SCENARIOS)

# Mot de passe généré au premier démarrage, de bout en bout (audit de conservation, décision D5) :
# le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1 ; le mot de passe doit
# être dans son fichier privé et nulle part ailleurs (journal, base), le fichier doit partir à la
# première connexion réussie de « admin ».
essai-premier-mdp: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_premier_mdp.py --c $(B)/mh-backoffice-san

# Banc du .env (BENCH_*) : un redémarrage garde les bases coupées ou sorties du banc dans Vigie.
.PHONY: essai-banc-redemarrage
essai-banc-redemarrage: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_banc_redemarrage.py --c $(B)/mh-backoffice-san

# Nom par défaut du flux SSR combiné (migration 0163) : nom neutre sur une installation neuve, valeur
# gardée telle quelle sur une installation déjà en service (ancien défaut ou valeur réglée), hub C
# (assainisseurs) sur des bases jetables, sur 127.0.0.1.
essai-ssr-defaut: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ssr_defaut.py --c $(B)/mh-backoffice-san

# Aucun identifiant dans les journaux ni dans les alertes, de bout en bout (audit de conservation,
# décision D4) : le hub C (assainisseurs) sur une base vide jetable, sur 127.0.0.1 ; ni adresse IP
# complète, ni nom de compte, ni texte tapé dans le champ « identifiant » ne doivent sortir dans
# le journal ni dans les tables alerts et error_reports ; adresse abrégée et numéro de compte à la place.
essai-journaux-d4: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_journaux_d4.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san

# Vigie du VBS (propre au hub C, éteinte par défaut) : essais unitaires (réglage, cache borné des
# décisions de vbsd), sous assainisseurs et sous valgrind, puis de bout en bout avec un faux vbsd
# écrit d'après la fiche d'interface (jamais le vrai) : éteint = 403 et aucun appel de vbsd ;
# allumé = cellules de la couverture et des rovers ; éteindre vide le cache, journalisé.
# (ALL_C += tests/test_vbs_vigie.c tests/test_vbs_runtime.c tests/test_vbs_couverture.c : après la définition d'ALL_C, plus bas.)
.PHONY: vbs-vigie-unitaire vbs-vigie-valgrind essai-vbs-vigie
check: vbs-vigie-unitaire essai-vbs-vigie
valgrind: vbs-vigie-valgrind
check: rovers-comptes-check
valgrind: rovers-comptes-valgrind
# État observé du moteur VBS (vbs_runtime.c) : lecture du rapport facultatif de vbsd (absent, illisible,
# périmé, en attente de références, modes), empreintes des références publiées, sous assainisseurs et
# sous valgrind ; rendu de la carte « État observé » de Vigie en français et en anglais (Node), avec un
# vbsd qui ne donne aucun rapport et avec un vbsd qui le donne.
.PHONY: test-vbs-runtime test-vbs-runtime-valgrind
check: test-vbs-runtime
valgrind: test-vbs-runtime-valgrind
$(B)/test-vbs-runtime-san: tests/test_vbs_runtime.c src/vbs_runtime.c src/vbs_runtime.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< src/vbs_runtime.c -ljansson -lcrypto -lm -o $@
$(B)/test-vbs-runtime-vg: tests/test_vbs_runtime.c src/vbs_runtime.c src/vbs_runtime.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< src/vbs_runtime.c -ljansson -lcrypto -lm -o $@
test-vbs-runtime: $(B)/test-vbs-runtime-san
	$<
	node tests/test_vbs_runtime.cjs
test-vbs-runtime-valgrind: $(B)/test-vbs-runtime-vg
	$(VG) $<

# Lecture honnête de la carte de couverture VBS (vbs_couverture.c, propre au hub C) : âge du calcul,
# état de vbsd, statut de chaque tuile ; sous assainisseurs et sous valgrind.
VBSC_SRC = src/vbs_couverture.c ../../c_port/src/gc_geo.c
.PHONY: test-vbs-couverture test-vbs-couverture-valgrind
check: test-vbs-couverture
valgrind: test-vbs-couverture-valgrind
$(B)/test-vbs-couverture-san: tests/test_vbs_couverture.c $(VBSC_SRC) src/vbs_couverture.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(VBSC_SRC) -ljansson -lm -o $@
$(B)/test-vbs-couverture-vg: tests/test_vbs_couverture.c $(VBSC_SRC) src/vbs_couverture.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< $(VBSC_SRC) -ljansson -lm -o $@
test-vbs-couverture: $(B)/test-vbs-couverture-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $<
	node tests/test_vbs_couverture.cjs
# De bout en bout (hub C sous assainisseurs, base jetable, 127.0.0.1) : GET /api/v1/vbs/coverage/assessment.
.PHONY: essai-vbs-couverture
check: essai-vbs-couverture
essai-vbs-couverture: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_couverture.py --c $(B)/mh-backoffice-san
# Décision de vbsd pour une position : fichiers et options passés (applied, supervised, inside-hull).
.PHONY: essai-vbs-decide
check: essai-vbs-decide
essai-vbs-decide: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_decide.py --c $(B)/mh-backoffice-san
test-vbs-couverture-valgrind: $(B)/test-vbs-couverture-vg
	$(VG) $<

$(B)/test-vbs-vigie-san: tests/test_vbs_vigie.c $(VBSV_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_vbs_vigie.c $(VBSV_SRC) -ljansson -lpthread -lm -o $@
$(B)/test-vbs-vigie-vg: tests/test_vbs_vigie.c $(VBSV_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_vbs_vigie.c $(VBSV_SRC) -ljansson -lpthread -lm -o $@
vbs-vigie-unitaire: $(B)/test-vbs-vigie-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-vbs-vigie-san
vbs-vigie-valgrind: $(B)/test-vbs-vigie-vg
	$(VG) $(B)/test-vbs-vigie-vg
essai-vbs-vigie: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_vigie.py --c $(B)/mh-backoffice-san

# Conservation à la seconde près (audit de conservation, G1, G2, G10 ; décisions D1 et D3) : pour
# chaque purge de mh-hubctl purge, une ligne 5 s plus vieille que la borne (effacée) et une 5 s
# plus jeune (gardée) ; plafond dur de 182 jours, réglage du back-office à la baisse seulement.
# Historique des envois des notifications d'alerte (hub C seul) : enregistrement, routes, purge.
essai-alertes-envois: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_alertes_envois.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san --hubctl $(B)/mh-hubctl-san

essai-conservation: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_conservation.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san
	node ../../scripts/test-hub-conservation-ui.cjs

# Même essai, base jetable et programmes à l'heure française (la CI est en UTC) : 60, 100, 120 et
# 182 jours avant décembre tombent en heure d'été ; une borne comptée en jours du calendrier du
# fuseau local et non en secondes s'y décale d'une heure.
essai-conservation-paris: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	TZ=Europe/Paris tools/base_jetable.sh $(PYTHON) -I tools/essai_conservation.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san

# Mouvement et type des rovers (propre au hub C, éteint par défaut) : le hub C seul sur une base
# jetable ; éteint = rien de calculé ni exporté ; allumé = vitesse, cap, milieu, type ; règles
# réglables ; export CSV sans adresse IP, position à 0,1° ; journal de modération. Puis la hauteur
# au-dessus du sol (tuiles SRTM, réglage à part éteint par défaut, extrait d'une vraie tuile), le
# script d'installation des tuiles (serveur local, sans réseau extérieur) et le réglage dans la page.
essai-rovers-mouvement: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rovers_mouvement.py --c $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rovers_agl.py --c $(B)/mh-backoffice-san --extrait tests/donnees/srtm
	$(PYTHON) -I ../../deploy/srtm/test_installer_tuiles.py
	node ../../scripts/test-hub-agl-ui.cjs

# Retrait d'un message aux rovers (propre au hub C, éteint par défaut) : le hub C seul sur une base
# jetable (127.0.0.1) ; éteint = rien de noté, réponse du POST inchangée ; allumé = message noté,
# retrait envoyé aux seuls appareils dont c'est encore le dernier message ; éteindre efface tout ;
# purge au plafond de conservation.
# Blocages d'adresses quand le caster ne répond pas (routes_rovers.c) : action enregistrée toujours
# journalisée, réponse « caster_pending » ; sous assainisseurs, puis le hub sous valgrind.
.PHONY: essai-moderation-caster essai-moderation-caster-vg essai-publication-caster
check: essai-publication-caster
essai-publication-caster: $(B)/mh-backoffice-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_publication_caster.py --c $(B)/mh-backoffice-san

essai-moderation-caster: $(B)/mh-backoffice-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_moderation_caster.py --c $(B)/mh-backoffice-san
valgrind: essai-moderation-caster-vg
essai-moderation-caster-vg: $(B)/mh-backoffice-san $(B)/mh-backoffice
	tools/base_jetable.sh $(PYTHON) -I tools/essai_moderation_caster.py --c $(B)/mh-backoffice-san --valgrind $(B)/mh-backoffice

# Données des pages Rovers de Vigie (rover_donnees.c, propre au hub C) : description d'une
# application, type déclaré par un appareil, noms des mers. Fonctions pures ici ; base et routes
# dans tools/essai_rover_donnees.py.
RDON_SRC = src/rover_donnees.c src/rover_type.c src/buf.c src/rover_controles.c
$(B)/test-rover-donnees-san: tests/test_rover_donnees.c $(RDON_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_rover_donnees.c $(RDON_SRC) -ljansson -lm -o $@
$(B)/test-rover-donnees-vg: tests/test_rover_donnees.c $(RDON_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_rover_donnees.c $(RDON_SRC) -ljansson -lm -o $@
$(B)/fuzz_rover_donnees: fuzz/fuzz_rover_donnees.c $(RDON_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(RDON_SRC) -ljansson -lm -o $@
FUZZ_TARGETS += fuzz_rover_donnees
fuzz: $(B)/fuzz_rover_donnees
.PHONY: test-rover-donnees test-rover-donnees-vg essai-rover-donnees essai-rover-donnees-vg
check: test-rover-donnees
test-rover-donnees: $(B)/test-rover-donnees-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-rover-donnees-san $(HUB_STATIC)/geo
valgrind: test-rover-donnees-vg essai-rover-donnees-vg
test-rover-donnees-vg: $(B)/test-rover-donnees-vg
	$(VG) $(B)/test-rover-donnees-vg $(HUB_STATIC)/geo
essai-rover-donnees: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rover_donnees.py --c $(B)/mh-backoffice-san
essai-rover-donnees-vg: $(B)/mh-backoffice-san $(B)/mh-backoffice
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rover_donnees.py --c $(B)/mh-backoffice-san --valgrind $(B)/mh-backoffice

essai-retrait-messages: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_retrait_messages.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san

# Âge des corrections vu par les rovers (propre au hub C, éteint par défaut) : le hub C seul sur une
# base jetable ; éteint = réponses du Rust, rien de rangé ; allumé = médiane sur 24 h dans
# /stats/bases/{mp} et /vbs/stats, relevé horaire (mh-hubctl purge), purge au plafond ; éteindre
# vide l'historique.
essai-age-corrections: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_age_corrections.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san

# Traces des rovers (propre au hub C ; aucune gardée par défaut) : le hub C, son mh-poller et un faux
# caster sur une base jetable ; coupé = aucun point GGA écrit ; allumé = points, durée raccourcie ou
# coupure = effacement immédiat et journal ; ROVER_TRACK_HOURS=0 accepté ; page Vigie FR et EN.
essai-traces-rovers: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san $(B)/faux-caster
	tools/base_jetable.sh $(PYTHON) -I tools/essai_traces_rovers.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san --hubctl $(B)/mh-hubctl-san

# Enregistrement des mesures des bases (propre au hub C ; éteint par défaut) : le hub C, mh-qc et un faux
# caster ; réglage pris en compte sans relance, base arrêtée seule, ménage, effacement ; pages Vigie.
.PHONY: essai-enregistrement-bases
check: essai-enregistrement-bases
essai-enregistrement-bases: $(B)/mh-backoffice-san $(B)/mh-qc-san $(B)/mh-ppp-san $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_enregistrement_bases.py --c $(B)/mh-backoffice-san --qc $(B)/mh-qc-san --ppp $(B)/mh-ppp-san --gnss $(B)/mh-gnss

# File des calculs PPK et fichiers des travaux des rovers : le hub C (4 connexions à la base) et son
# mh-poller sur une base jetable ; calculs en attente sans connexion, calculs interrompus clos au
# démarrage, fichiers effacés avec le compte, dossiers sans travail ramassés.
.PHONY: essai-ppk-file
check: essai-ppk-file
essai-ppk-file: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ppk_file.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san --gnss $(B)/mh-gnss

# Date d'un journal de rover (src/ppk_date.c, propre au hub C) : trames fabriquées ; puis, par le hub, des
# journaux de 1 à 10 jours et au changement de semaine, avec et sans éphémérides, l'archive de la semaine
# d'à côté présente.
PPK_DATE_SRC = src/ppk_date.c ../../c_port/src/gc_geo.c
$(B)/test-ppk-date-san: tests/test_ppk_date.c $(PPK_DATE_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ppk_date.c $(PPK_DATE_SRC) $(GNSS_LIB_SAN) -lm -o $@
$(B)/test-ppk-date-vg: tests/test_ppk_date.c $(PPK_DATE_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ppk_date.c $(PPK_DATE_SRC) $(GNSS_LIB) -lm -o $@
.PHONY: test-ppk-date test-ppk-date-vg essai-ppk-date
check: test-ppk-date essai-ppk-date
test-ppk-date: $(B)/test-ppk-date-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ppk-date-san
valgrind: test-ppk-date-vg
test-ppk-date-vg: $(B)/test-ppk-date-vg
	$(VG) $(B)/test-ppk-date-vg
# Calcul PPK complet (src/ppk.c) sur une archive et des journaux simulés, positions comparées à la vérité.
$(B)/test-ppk-san: tests/test_ppk.c $(GNSS_TOOL_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ppk.c $(GNSS_TOOL_SRC) $(GNSS_LIB_SAN) -levent_openssl -levent -lssl -lcrypto -ljansson -lz -lpthread -lm -o $@
.PHONY: test-ppk
check: test-ppk
test-ppk: $(B)/test-ppk-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ppk-san
essai-ppk-date: $(B)/mh-backoffice-san $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ppk_date.py --c $(B)/mh-backoffice-san --gnss $(B)/mh-gnss

# Essais de sécurité de la lecture du corps des requêtes (audit de décembre 2026, H-01 à H-03) :
# limite du corps, dépôt volumineux refusé avant sa lecture, corps en morceaux décodé au fil de
# l'eau. Le hub C seul, sur une copie de la base modèle du banc (« make banc » ou « banc.py
# preparer » d'abord) ; mémoire et temps de calcul mesurés sur le programme sans assainisseur.
# Routes du contrôle de bascule (propres au hub C, fermées par défaut) : le hub C seul sur une
# base jetable (127.0.0.1), avec le script deploy/bascule/controle-bascule.sh qui relit ses réglages.
essai-bascule: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_bascule.py --c $(B)/mh-backoffice-san

# État du décideur de bascule du caster (lecture seule, fermé par défaut) : le hub C seul sur une
# base jetable (127.0.0.1). DECIDEUR=…/caster-bascule (dépôt du caster) ajoute la relecture d'un
# fichier écrit par le vrai décideur.
essai-secours-caster: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_secours_caster.py --c $(B)/mh-backoffice-san $(if $(DECIDEUR),--decideur $(DECIDEUR))

essai-corps: $(B)/mh-backoffice
	$(PYTHON) -I tools/essai_corps.py --c $(B)/mh-backoffice

# Audit de sécurité, P-02 : connexions qui ne lisent pas leur réponse (mémoire du hub mesurée ;
# RUST=… pour jouer le même essai sur le hub Rust). Le banc doit être prêt.
essai-contre-pression: $(B)/mh-backoffice
	$(PYTHON) -I tools/essai_contre_pression.py --c $(B)/mh-backoffice $(if $(ESSAI_RUST),--rust $(RUST))

# Audit de sécurité, P-11 et P-12 : sockets héritées par vbsd, boucle d'accept quand les
# descripteurs manquent (ESSAI_RUST=1 pour jouer aussi le hub Rust). Le banc doit être prêt.
essai-descripteurs: $(B)/mh-backoffice
	$(PYTHON) -I tools/essai_descripteurs.py --c $(B)/mh-backoffice $(if $(ESSAI_RUST),--rust $(RUST))

# Audit de sécurité de décembre 2026, P-10 : sur les deux routes de dépôt volumineux, le rôle est
# vérifié avant la lecture du corps (un lecteur reçoit 403 sans faire lire 120 Mio).
# ESSAI_RUST=1 joue aussi l'essai sur le hub Rust. Le banc doit être prêt (make banc ou banc.py preparer).
essai-depot-role: $(B)/mh-backoffice
	$(PYTHON) -I tools/essai_depot_role.py --c $(B)/mh-backoffice $(if $(ESSAI_RUST),--rust $(RUST))

# Audit de sécurité de décembre 2026, P-03 : passerelle WebSocket des rovers, rover qui ne lit plus
# (la lecture du caster est suspendue, la mémoire du hub reste bornée). ESSAI_RUST=1 : hub Rust aussi.
essai-passerelle-ws: $(B)/mh-backoffice
	$(PYTHON) -I tools/essai_passerelle_ws.py --c $(B)/mh-backoffice $(if $(ESSAI_RUST),--rust $(RUST))

# Audit de sécurité de décembre 2026, P-07 : un caster muet (GET /health) ou une résolution de nom
# lente (passerelle des rovers) ne gèlent plus le hub. ESSAI_RUST=1 : hub Rust aussi.
essai-appels-sortants: $(B)/mh-backoffice $(B)/getaddrinfo-lent.so
	$(PYTHON) -I tools/essai_appels_sortants.py --c $(B)/mh-backoffice --lent $(B)/getaddrinfo-lent.so $(if $(ESSAI_RUST),--rust $(RUST))

# Audit de sécurité de décembre 2026, P-06 et P-08 : fichiers d'échange du hub hors du dossier du
# caster (verrou pris de l'extérieur, cache forgé). ESSAI_RUST=1 : hub Rust aussi.
essai-fichiers-partages: $(B)/mh-backoffice
	$(PYTHON) -I tools/essai_fichiers_partages.py --c $(B)/mh-backoffice $(if $(ESSAI_RUST),--rust $(RUST))

# Vérification de bout en bout, étape 1 : les essais d'intégration du hub Rust (crates/hub/tests/)
# rejoués contre le hub Rust et le hub C, dans un espace réseau privé (unshare, sans droits).
# Tableau de correspondance : build/verif-integration/correspondance.md (TABLEAU=… pour le copier).
# Sortie du Rust, étape 4 : le côté Rust est relu de tests/reference-rust/verif-integration (figé
# par verif-integration-figer, le dernier rejeu vert avec le hub Rust) ; verif-integration-rust
# rejoue encore le hub Rust vivant, tant qu'il est dans le dépôt.
VI_DEPS = $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san $(B)/mh-outil $(B)/mh-gnss
ALL_C += tests/integration_ppk.c
$(B)/integration-ppk: tests/integration_ppk.c $(GNSS_TOOL_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(GNSS_TOOL_SRC) $(GNSS_LIB_SAN) -levent_openssl -levent -lssl -lcrypto -ljansson -lz -lpthread -lm -o $@

.PHONY: verif-integration-c contre-integration-c
verif-integration-c: $(VI_DEPS) $(B)/integration-ppk
	$(PYTHON) -I tools/verif_integration.py rejouer --c-seul --c $(B)/mh-backoffice-san $(ESSAIS)

contre-integration-c: $(VI_DEPS) $(B)/integration-ppk
	$(PYTHON) -I tools/contre_integration_c.py

.PHONY: verif-integration-rust verif-integration-figer
verif-integration: $(VI_DEPS)
	@$(PYTHON) -I tools/reference_rust.py exiger $@ $(REF_RUST)/verif-integration
	$(PYTHON) -I tools/verif_integration.py rejouer --reference $(REF_RUST)/verif-integration --c $(B)/mh-backoffice-san $(if $(TABLEAU),--tableau $(TABLEAU)) $(ESSAIS)
verif-integration-rust:
	@$(call exiger_rust,verif-integration-rust)
	$(MAKE) $(VI_DEPS)
	$(PYTHON) -I tools/verif_integration.py rejouer --rust $(RUST) --c $(B)/mh-backoffice-san $(if $(TABLEAU),--tableau $(TABLEAU)) $(ESSAIS)
# Contre-épreuve des références figées en service (long : hors de check) : référence falsifiée ou hub
# C changé → la preuve échoue (tools/essai_reference_dynamique.py).
# essai-reference-banc : seulement les cas du banc (référence figée de make banc, cas 7 à 11).
.PHONY: essai-reference-dynamique essai-reference-banc
essai-reference-dynamique: $(VI_DEPS) $(BANC_DEPS)
	$(PYTHON) -I tools/essai_reference_dynamique.py --c $(B)/mh-backoffice-san --caster $(CASTER)
essai-reference-banc: $(BANC_DEPS)
	$(PYTHON) -I tools/essai_reference_dynamique.py --banc-seul --c $(B)/mh-backoffice-san
verif-integration-figer:
	@$(call exiger_rust,verif-integration-figer)
	$(MAKE) $(VI_DEPS)
	$(PYTHON) -I tools/verif_integration.py rejouer --rust $(RUST) --c $(B)/mh-backoffice-san --figer $(REF_RUST)/verif-integration $(if $(COMPLETER),--completer $(ESSAIS))

# Politique de sécurité de contenu (audit F-09, propre au hub C) en service : hub Rust et deux hubs C
# (mode rapport, mode bloquant) côte à côte dans l'espace réseau privé ; parité des pages, en-têtes,
# empreintes recalculées hors du C, puis Chromium (Playwright, scripts/test-hub-csp.cjs) : aucune
# violation en mode bloquant, injections et mise en cadre refusées. CSP_OPTS=--sans-navigateur pour
# une machine sans Playwright.
# Fichiers de l'image du hub (deploy/docker/hub.Dockerfile) : la même arborescence, refaite
# sans Docker, suffit au hub pour démarrer et servir la charte et la police ; sans les polices,
# il refuse de démarrer.
# Ancienne interface (sortie du Rust, étape 3) : ce qui la tient encore ; échoue si un lien de
# repli de la coquille Vigie vise une vue qu'elle n'a pas. « make ancienne-interface » : le relevé.
.PHONY: ancienne-interface ancienne-interface-check
check: ancienne-interface-check
ancienne-interface:
	$(PYTHON) -I tools/ancienne_interface.py
ancienne-interface-check:
	$(PYTHON) -I tools/ancienne_interface.py --verifier > /dev/null
	$(PYTHON) -I tools/essai_ancienne_interface.py

# Commande « gnss-ppp post --blq » (#174 : surcharge océanique jamais muette), sur mh-ppp, le
# programme livré sous ce nom (venu de crates/hub/tests, sortie du Rust, étape 2).
.PHONY: essai-ppp-blq
check: essai-ppp-blq
essai-ppp-blq: $(B)/mh-ppp
	tools/essai_ppp_blq.sh $(B)/mh-ppp

essai-image: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_image_fichiers.py --c $(B)/mh-backoffice-san

# Sortie du Rust, étape 4 : réponses du hub Rust relues de tests/reference-rust/verif-csp (figées par
# verif-csp-figer) ; verif-csp-rust fait encore tourner le hub Rust, tant qu'il est dans le dépôt.
.PHONY: verif-csp-rust verif-csp-figer
verif-csp: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san $(B)/mh-outil $(B)/faux-caster $(B)/mh-gnss
	$(PYTHON) -I tools/verif_csp.py --reference $(REF_RUST)/verif-csp --c $(B)/mh-backoffice-san $(CSP_OPTS)
verif-csp-rust:
	@$(call exiger_rust,verif-csp-rust)
	$(MAKE) $(B)/mh-backoffice-san $(B)/mh-poller-san
	$(PYTHON) -I tools/verif_csp.py --rust $(RUST) --c $(B)/mh-backoffice-san $(CSP_OPTS)
verif-csp-figer:
	@$(call exiger_rust,verif-csp-figer)
	$(MAKE) $(B)/mh-backoffice-san $(B)/mh-poller-san
	$(PYTHON) -I tools/verif_csp.py --rust $(RUST) --c $(B)/mh-backoffice-san --figer $(REF_RUST)/verif-csp

# Le profil réservé à une future page WebAssembly ('wasm-unsafe-eval') n'est servi par aucune route,
# et aucune source du hub n'écrit 'unsafe-eval' dans une politique.
# VERIF_DIR des vérifications en service : documentée = lue, et règle le dossier du banc.
verif-dir-check:
	$(PYTHON) -I tools/test_verif_dir.py

csp-check:
	@if grep -ln "MH_CSP_PAGE_WASM" src/*.c | grep -v '^src/csp\.c$$'; then \
	  echo "csp-check : le profil MH_CSP_PAGE_WASM est employé hors de src/csp.c (page WebAssembly non décidée)"; exit 1; fi
	@if grep -n "wasm-unsafe-eval\|'unsafe-eval'" src/*.c src/*.h | grep -v '^src/csp\.[ch]:'; then \
	  echo "csp-check : 'unsafe-eval' ou 'wasm-unsafe-eval' écrit hors de src/csp.c"; exit 1; fi
	@echo "csp-check : profil WebAssembly réservé, servi par aucune route"

# Vérification de bout en bout, étape 2 : le hub C complet (mh-backoffice, mh-poller, mh-qc,
# mh-transform, mh-host, mh-mcp) avec le vrai caster du dépôt, à côté du hub Rust complet, dans les
# mêmes conditions. RUST_DIR : dossier des programmes Rust ; CASTER : le caster C23, construit depuis
# la copie épinglée ../../caster/ par ../../scripts/caster-c23.sh (dans ../../target/caster-c23/,
# jamais dans la copie) ; un autre caster se donne par CASTER=chemin, alors rien n'est construit.
RUST_DIR ?= $(dir $(RUST))
CASTER_C23 := $(abspath ../../target/caster-c23/caster)
CASTER ?= $(CASTER_C23)
.PHONY: caster-c23
caster-c23:
	$(if $(filter $(CASTER_C23),$(abspath $(CASTER))),../../scripts/caster-c23.sh >/dev/null)
# Sortie du Rust, étape 4 : la pile Rust est relue de tests/reference-rust/verif-hub-complet (figée par
# verif-hub-complet-figer, dernier passage vert avec le hub Rust) ; verif-hub-complet-rust (et TEMOIN=1)
# fait encore tourner la pile Rust, tant qu'elle est dans le dépôt.
VHC_DEPS = caster-c23 $(B)/mh-backoffice-san $(B)/mh-hubctl-san $(B)/mh-poller-san $(B)/mh-qc-san $(B)/mh-transform-san $(B)/mh-host-san $(B)/mh-mcp-san $(B)/mh-gnss
.PHONY: verif-hub-complet-rust verif-hub-complet-figer verif-hub-complet-c
# Les contre-épreuves démarrent aussi la pile complète, y compris depuis un build vide.
essai-reference-dynamique: $(VHC_DEPS)
.PHONY: essai-reference-pile essai-reference-pages
essai-reference-pile: $(VHC_DEPS)
	$(PYTHON) -I tools/essai_reference_dynamique.py --cas 5 --caster $(CASTER)
essai-reference-pages: $(VI_DEPS)
	$(PYTHON) -I tools/essai_reference_dynamique.py --cas 6 --c $(B)/mh-backoffice-san
verif-hub-complet: $(VHC_DEPS)
	$(PYTHON) -I tools/verif_hub_complet.py --reference $(REF_RUST)/verif-hub-complet --c-dir $(B) --caster $(CASTER)
	$(PYTHON) -I tools/essai_contrat_hub_complet.py
# La pile C seule, jugée par ses propres contrôles, sans relevé du Rust (chaque semaine, c23-preuves.yml).
verif-hub-complet-c: $(VHC_DEPS)
	$(PYTHON) -I tools/verif_hub_complet.py --c-seul --c-dir $(B) --caster $(CASTER)
	$(PYTHON) -I tools/essai_contrat_hub_complet.py
verif-hub-complet-rust:
	@$(call exiger_rust,verif-hub-complet-rust)
	$(MAKE) $(VHC_DEPS)
	$(PYTHON) -I tools/verif_hub_complet.py --rust-dir $(RUST_DIR) --c-dir $(B) --caster $(CASTER) $(if $(TEMOIN),--temoin)
	$(if $(TEMOIN),,$(PYTHON) -I tools/essai_contrat_hub_complet.py)
# Le premier renouvellement conserve le témoin de migration sous
# tests/hub-complet-historique.json, à versionner avec le jeu renouvelé.
# L'essai contrôle séparément cette archive et les sommes du jeu actif.
verif-hub-complet-figer:
	@$(call exiger_rust,verif-hub-complet-figer)
	$(MAKE) $(VHC_DEPS)
	$(PYTHON) -I tools/verif_hub_complet.py --rust-dir $(RUST_DIR) --c-dir $(B) --caster $(CASTER) --figer $(REF_RUST)/verif-hub-complet
	$(PYTHON) -I tools/essai_contrat_hub_complet.py

# Vérification de bout en bout, étape 3, premier volet : la Station autonome (sans hub ni caster
# RTK Community), deux passages de la même Station comparés. STATION_C : son exécutable.
# La Station C vient de son dépôt public, à la version choisie par scripts/station-c23.sh.
STATION_C23 := $(abspath ../../target/station-c23/rtkc-station)
STATION_C ?= $(STATION_C23)
.PHONY: station-c23
station-c23:
	$(if $(filter $(STATION_C23),$(abspath $(STATION_C))),../../scripts/station-c23.sh >/dev/null)
# Le programme unique, deux sources TCP simulées, aucune commande au matériel.
.PHONY: essai-station-unique
essai-station-unique: station-c23
	unshare -rn $(PYTHON) -I ../../scripts/essai-station-unique.py "$(abspath $(STATION_C))"

# Appairage et première diffusion d'une vraie Station C avec le hub C et le vrai caster : rejoués
# chaque semaine par c23-preuves.yml, et à la main (git prend les sources de la Station).
.PHONY: essai-appairage-station
essai-appairage-station: caster-c23 station-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-qc-san $(B)/mh-gnss
	tools/base_jetable.sh $(PYTHON) -I tools/essai_appairage_station.py --c $(B)/mh-backoffice-san \
	  --poller $(B)/mh-poller-san --qc $(B)/mh-qc-san --mh-gnss $(B)/mh-gnss \
	  --caster $(CASTER) --station $(STATION_C)
.PHONY: verif-station-autonome-c verif-station-chaine-c verif-chaine-corrections-c
verif-station-autonome-c: station-c23 $(B)/mh-gnss
	$(PYTHON) -I tools/verif_station.py autonome --c $(STATION_C)

# Étape 3, second volet : la Station et le rover avec le hub et le vrai caster, tout en C (appairage par la
# page locale de la Station, réglage de la télémétrie, flux de corrections jusqu'au rover, au client
# NTRIP et à la passerelle WebSocket, télémétrie, mise à jour, coupures). ROVER_C : l'exécutable du rover.
ROVER_C ?= ../../c_port/build-rover-asan/rtkc-rover
verif-station-chaine-c: caster-c23 station-c23 $(B)/mh-backoffice-san $(B)/mh-hubctl-san $(B)/mh-poller-san $(B)/mh-qc-san $(B)/mh-transform-san $(B)/mh-host-san $(B)/mh-mcp-san $(B)/mh-gnss
	$(PYTHON) -I tools/verif_station_chaine.py --c-dir $(B) --caster $(abspath $(CASTER)) \
	  --station-c $(abspath $(STATION_C)) --rover-c $(abspath $(ROVER_C))

# Vérification de bout en bout, étape 4 : la chaîne complète des corrections, tout en C. Récepteurs d'un
# réseau simulé rejoué → Station → caster → station virtuelle (gnss-vrs) → rover, et base la plus proche,
# sans hub. VRS_C : gnss-vrs ; SIM : gnss-sim (réseau simulé), par défaut mh-gnss-sim, le simulateur du
# hub C (mêmes fichiers que le Rust, octet pour octet : compare-gnss-sim).
VRS_C ?= ../../c_port/build/gnss-vrs
SIM ?= $(B)/mh-gnss-sim
verif-chaine-corrections-c: caster-c23 station-c23 $(if $(filter $(B)/mh-gnss-sim,$(SIM)),$(B)/mh-gnss-sim)
	$(PYTHON) -I tools/verif_chaine_corrections.py --sim $(abspath $(SIM)) --caster $(abspath $(CASTER)) \
	  --vrs-c $(abspath $(VRS_C)) --station-c $(abspath $(STATION_C)) --rover-c $(abspath $(ROVER_C))

# Table des routes (src/routes_table.c) : source C éditée à la main. Cohérence propre au C toujours
# (forme, motifs, gestionnaires tous définis dans mh-backoffice, contre-épreuve) ; parité avec le
# routeur Rust tant qu'il existe. `make routes` n'existe plus : la table ne se régénère pas.
routes-check: $(B)/mh-backoffice-san
	$(PYTHON) -I tools/routes_coherence.py src/routes_table.c --binaire $(B)/mh-backoffice-san
	$(PYTHON) -I tools/essai_routes_coherence.py src/routes_table.c
	$(PYTHON) -I tools/routes_rust.py --reference $(REF_RUST)/routes/routes.json --verifier src/routes_table.c

# Migrations déplacées (sortie du Rust, étape 4 : crates/hub/migrations → migrations/) : une base
# migrée depuis le dossier actuel accepte le même contenu sous le nouveau nom (numéros et empreintes
# SHA-384 inchangés), et refuse un octet changé ou un fichier renuméroté.
.PHONY: essai-migrations-deplacees essai-sans-rust
essai-migrations-deplacees: $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_migrations_deplacees.py --hubctl $(B)/mh-hubctl-san \
	  --migrations $(HUB_MIGRATIONS)
check: essai-migrations-deplacees

# Le hub C dans une copie du dépôt SANS crates/hub (données posées comme à l'étape 4) : normes,
# essais, valgrind, image. SANS_RUST_DIR : dossier vide (créé) ; SANS_RUST_CIBLES : cibles.
SANS_RUST_DIR ?= $(abspath $(B)/sans-rust)
essai-sans-rust:
	tools/essai_sans_rust.sh $(SANS_RUST_DIR) $(SANS_RUST_CIBLES)

# Requêtes reprises du hub Rust (src/sql_rust.h) : texte identique à celui du Rust, figé avant son
# retrait (tests/reference-rust/sql-rust). Gabarits des pages HTML du hub Rust (format!) :
# src/pages_rust.h, figés de même (tests/reference-rust/pages-rust).
pages-check:
	@$(PYTHON) -I tools/reference_rust.py verifier $(REF_RUST)/pages-rust >/dev/null
	@cmp -s $(REF_RUST)/pages-rust/pages_rust.h src/pages_rust.h \
	  || { echo "src/pages_rust.h ne suit plus les gabarits du hub Rust figés ($(REF_RUST)/pages-rust)"; exit 1; }
	@echo "pages-check : gabarits identiques à ceux du Rust (référence figée)"

sql-rust-check:
	@$(PYTHON) -I tools/reference_rust.py verifier $(REF_RUST)/sql-rust >/dev/null
	@cmp -s $(REF_RUST)/sql-rust/sql_rust.h src/sql_rust.h \
	  || { echo "src/sql_rust.h ne suit plus les requêtes du hub Rust figées ($(REF_RUST)/sql-rust)"; exit 1; }
	@echo "sql-rust-check : $$(grep -c '^#define SQL_' src/sql_rust.h) requêtes identiques à celles du Rust (référence figée)"

# Aucune requête construite à l'exécution : PQexec, PQexecParams et PQprepare ne sont appelés
# que dans db.c (macro mh_q, qui exige un littéral) ; db.c lui-même n'en construit pas.
ALL_C += tests/mesure_surveillance.c
ALL_C += tests/test_suivi_groupe.c
.PHONY: essai-suivi-groupe mesure-suivi-groupe
check: essai-suivi-groupe
$(B)/test-suivi-groupe-san: tests/test_suivi_groupe.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(TEST_POLLER_SRC) $(HUB_LIBS) -Wl,--wrap=mh_mapi_net -o $@
$(B)/mesure-suivi-groupe: tests/test_suivi_groupe.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $< $(TEST_POLLER_SRC) $(HUB_LIBS) -Wl,--wrap=mh_mapi_net -o $@
essai-suivi-groupe: $(B)/mh-hubctl-san $(B)/test-suivi-groupe-san
	tools/base_jetable.sh env ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(PYTHON) -IB tools/essai_suivi_groupe.py $(B)/test-suivi-groupe-san
mesure-suivi-groupe: $(B)/mh-hubctl-san $(B)/mesure-suivi-groupe
	tools/base_jetable.sh $(PYTHON) -IB tools/essai_suivi_groupe.py $(B)/mesure-suivi-groupe --mesure

.PHONY: essai-surveillance-heures mesure-surveillance-heures
$(B)/mesure-surveillance: tests/mesure_surveillance.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $< $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@
mesure-surveillance-heures: $(B)/mh-hubctl-san $(B)/mesure-surveillance
	tools/base_jetable.sh $(PYTHON) -IB tools/mesure_surveillance_heures.py $(B)/mesure-surveillance
check: essai-surveillance-heures
essai-surveillance-heures: $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -IB tools/essai_surveillance_heures.py

sql-check:
	@! grep -nE 'PQexec(Params|Prepared)?\(|PQprepare\(' src/*.c | grep -v '^src/db.c:' \
	  || { echo "appel direct à libpq hors de src/db.c"; exit 1; }
	@! grep -nE 'mh_db_exec_\(' src/*.c | grep -vE '^src/db\.c:' \
	  || { echo "mh_db_exec_ appelé directement : passer par mh_q (littéral)"; exit 1; }
	@! grep -nE 'mh_db_exec_script\(' src/*.c | grep -vE '^src/(db|migrate)\.c:' \
	  || { echo "mh_db_exec_script réservé aux migrations"; exit 1; }
	@echo "sql-check : requêtes toutes littérales"

# Norme : C23 seul, -std=c23, sans compatibilité C17 (src/compat.h).
# Chaque fichier C est compilé par gcc 14 et par clang 18 : 0 avertissement attendu.
ALL_C = $(HUB_SRC) $(CORE_SRC) $(POLLER_SRC) $(QC_CLI_SRC) $(CPORT_SRC) src/poller.c src/poller_main.c tools/mh_auth_cli.c tools/faux_caster.c tools/getaddrinfo_lent.c tests/test_carte.c tests/test_csp.c tests/test_csp_releve.c tests/test_conservation.c tests/test_alertes_envois.c tests/test_virtuels.c tests/test_fenetres.c tests/test_bascule.c tests/test_secours_caster.c fuzz/fuzz_secours_caster.c tests/test_premier_mdp.c tests/test_maj_adresse.c src/maj_adresse.c tests/test_auth.c tests/test_socle.c tests/test_poller.c tests/test_dns.c tests/test_qc.c tests/test_sky.c tests/test_archive.c tests/test_service_probe.c tools/mh_auth_cli.c tools/mh_outil.c tools/mh_gnss.c tools/mh_qc_cli.c $(TRANSFORM_SRC) $(HUBCTL_SRC) $(QC_MAIN_SRC) tests/test_transform.c tools/mh_transform_cli.c tests/test_hubctl.c tests/test_host.c $(HOST_AGENT_SRC) tests/test_tls.c tools/mh_tls_cli.c tests/test_frontal.c tools/mh_frontal_cli.c tests/test_position_auto.c tests/test_rover_type.c tests/test_srtm.c tests/test_rover_messages.c tests/test_age_corrections.c tests/test_mail_smtp.c tests/test_qc_demarrage.c \
        tools/md_cli.c tests/test_markdown.c $(MCP_SRC) tests/test_mcp.c $(wildcard fuzz/*.c) $(VIGIE_C)
ALL_C += tests/test_sourcetable.c
ALL_C += $(wildcard tests/test_donnees_*.c)
ALL_C += tests/test_host_detail.c
ALL_C += tests/test_vbs_vigie.c tests/test_vbs_runtime.c
ALL_C += tests/test_demo.c
ALL_C += tests/test_demo_vbs.c
ALL_C += tests/test_demo_calculs.c
ALL_C += $(RC_C)
ALL_C += tests/test_rover_donnees.c fuzz/fuzz_rover_donnees.c
ALL_C += tests/test_api_gzip.c
# Interface Vigie (vigie.mk) : route, essai et outil d'intégration.
ALL_C += src/routes_vigie.c tests/test_vigie_fichiers.c ../../c_port/vigie/embarquer.c
# Carte de chaleur de rovers/stats récrite (rovers_carte_sql.h) : outil de construction et essai.
ALL_C += tools/rovers_carte_gen.c tests/test_rovers_carte.c
# Cache et compression des fichiers Vigie (vigie_entetes.c), pays et régions en mémoire (bases_lieux.c).
ALL_C += src/vigie_entetes.c tests/test_vigie_entetes.c fuzz/fuzz_vigie_entetes.c
# Aperçu de catalogues fournis localement. Seules les fonctions pures sont liées à cet outil.
ALL_C += tools/mh_amonts.c tools/mh_amonts_table.c tools/mh_amonts_collecte.c
AMONTS_TABLE_SRC = tools/mh_amonts_table.c src/sourcetable.c src/text.c src/castercfg.c src/http.c
AMONTS_SRC = tools/mh_amonts.c $(AMONTS_TABLE_SRC)
AMONTS_HDR = tools/mh_amonts_table.h $(HUB_HDR)
AMONTS_COLLECTE_SRC = tools/mh_amonts_collecte.c $(AMONTS_TABLE_SRC) src/meteo_http.c src/buf.c
AMONTS_LIBS = -levent_openssl -levent -lssl -lcrypto
AMONTS_FLAGS = -ffunction-sections -fdata-sections -Wl,--gc-sections
$(B)/mh-amonts: $(AMONTS_SRC) $(AMONTS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(HARDEN) $(AMONTS_FLAGS) $(AMONTS_SRC) -lcrypto $(LDHARDEN) -o $@
$(B)/mh-amonts-san: $(AMONTS_SRC) $(AMONTS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(AMONTS_FLAGS) $(AMONTS_SRC) -lcrypto -o $@
$(B)/mh-amonts-collecte: $(AMONTS_COLLECTE_SRC) $(AMONTS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(HARDEN) $(AMONTS_FLAGS) $(AMONTS_COLLECTE_SRC) $(AMONTS_LIBS) $(LDHARDEN) -o $@
$(B)/mh-amonts-collecte-san: $(AMONTS_COLLECTE_SRC) $(AMONTS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(AMONTS_FLAGS) $(AMONTS_COLLECTE_SRC) $(AMONTS_LIBS) -o $@
.PHONY: essai-amonts essai-amonts-collecte
check: essai-amonts essai-amonts-collecte
essai-amonts-collecte: $(B)/mh-amonts-collecte-san $(B)/mh-amonts-san
	$(PYTHON) -I tests/essai_amonts_collecte.py $(B)/mh-amonts-collecte-san $(B)/mh-amonts-san
essai-amonts: $(B)/mh-amonts-san
	$(PYTHON) -I tests/essai_amonts.py $(B)/mh-amonts-san

# Relais de point fixe, sur demande uniquement.
ALL_C += tools/mh_relais.c
RELAIS_SRC = tools/mh_relais.c src/ntrip.c src/buf.c src/http.c src/text.c src/b64.c src/castercfg.c
$(B)/mh-relais: $(RELAIS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(HARDEN) $(AMONTS_FLAGS) $(RELAIS_SRC) $(AMONTS_LIBS) $(LDHARDEN) -o $@
$(B)/mh-relais-san: $(RELAIS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(AMONTS_FLAGS) $(RELAIS_SRC) $(AMONTS_LIBS) -o $@
.PHONY: essai-relais
check: essai-relais
essai-relais: $(B)/mh-relais-san
	$(PYTHON) -I tests/essai_relais.py $(B)/mh-relais-san

# Réplication locale des catalogues.
ALL_C += tools/mh_sites.c
SITES_SRC = tools/mh_sites.c $(AMONTS_TABLE_SRC)
$(B)/mh-sites: $(SITES_SRC) $(AMONTS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(HARDEN) $(AMONTS_FLAGS) $(SITES_SRC) -ljansson -lcrypto $(LDHARDEN) -o $@
$(B)/mh-sites-san: $(SITES_SRC) $(AMONTS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(AMONTS_FLAGS) $(SITES_SRC) -ljansson -lcrypto -o $@
.PHONY: essai-sites
check: essai-sites
essai-sites: $(B)/mh-sites-san
	$(PYTHON) -I tests/essai_sites.py $(B)/mh-sites-san

# Contrôle de la diffusion des adoptions (mh-poller seulement) et son essai.
ALL_C += src/adoption_diffusion.c src/adoption_pur.c tests/test_adoption.c
# Lecteur isolé de l'archive et reconstruction des seules données PostgreSQL.
SAUV_SRC = src/sauvegarde_archive.c src/versions_etiquette.c
SAUV_LIB = -ljansson -lcrypto -lz
ALL_C += $(SAUV_SRC) src/sauvegarde_main.c src/sauvegarde_sql.c tests/test_sauvegarde_archive.c fuzz/fuzz_sauvegarde.c
$(B)/mh-sauvegarde: src/sauvegarde_main.c $(SAUV_SRC) src/sauvegarde_archive.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) $(filter %.c,$^) $(SAUV_LIB) -o $@
$(B)/mh-sauvegarde-sql: src/sauvegarde_sql.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) $< -o $@
all: $(B)/mh-sauvegarde-sql
$(B)/test-sauvegarde-san: tests/test_sauvegarde_archive.c $(SAUV_SRC) src/sauvegarde_archive.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(filter %.c,$^) $(SAUV_LIB) -o $@
$(B)/fuzz-sauvegarde: fuzz/fuzz_sauvegarde.c $(SAUV_SRC) src/sauvegarde_archive.h | $(B)
	clang-18 $(CPPFLAGS) $(WARN) $(SAN) -fsanitize=fuzzer $(filter %.c,$^) $(SAUV_LIB) -o $@
.PHONY: sauvegarde-check fuzz-sauvegarde
$(B)/test-sauvegarde-sql-san: src/sauvegarde_sql.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< -o $@
sauvegarde-check: $(B)/test-sauvegarde-san $(B)/test-sauvegarde-sql-san
	$(B)/test-sauvegarde-san
	$(PYTHON) -I tools/test_sauvegarde_sql.py $(B)/test-sauvegarde-sql-san
	$(PYTHON) -I tools/test_agent_sauvegarde.py
	$(PYTHON) -I ../../deploy/host/test_unites.py
	$(PYTHON) -I ../../deploy/frontal/test_pages_publiques.py
.PHONY: essai-sauvegarde-vigie
essai-sauvegarde-vigie: $(B)/mh-backoffice-san $(B)/mh-hubctl-san $(B)/mh-sauvegarde $(B)/mh-sauvegarde-sql
	tools/base_jetable.sh $(PYTHON) -I tools/essai_sauvegarde_vigie.py --c $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_sauvegarde_ancienne.py --c $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_sauvegarde_reprise.py --c $(B)/mh-backoffice-san
check: essai-sauvegarde-vigie
check: sauvegarde-check
FUZZ_SAUVEGARDE_RUNS ?= 10000
fuzz: fuzz-sauvegarde
fuzz-sauvegarde: $(B)/fuzz-sauvegarde $(B)/test-sauvegarde-san
	mkdir -p $(B)/corpus-sauvegarde
	$(B)/test-sauvegarde-san --seed > $(B)/corpus-sauvegarde/archive
	$(B)/fuzz-sauvegarde -runs=$(FUZZ_SAUVEGARDE_RUNS) $(B)/corpus-sauvegarde

NORMES_CC ?= gcc-14 clang-18
normes: $(B)/gen/rovers_stats_carte.h
	@set -e; for cc in $(NORMES_CC); do \
	  command -v $$cc >/dev/null || { echo "$$cc absent"; exit 1; }; \
	  for f in $(sort $(ALL_C)); do \
	    $$cc $(CPPFLAGS) $(WARN) $(HARDEN) -O2 -c $$f -o /dev/null \
	      || { echo "ÉCHEC : $$cc -std=$(STD) $$f"; exit 1; }; \
	  done; \
	  echo "normes : $$cc -std=$(STD) : $(words $(sort $(ALL_C))) fichiers, 0 avertissement"; \
	  for f in $(sort $(GNSS_SRC)); do \
	    $$cc $(CPORT_FLAGS) $(HARDEN) -O2 -c $$f -o /dev/null \
	      || { echo "ÉCHEC : $$cc -std=$(STD) $$f"; exit 1; }; \
	  done; \
	  echo "normes : $$cc -std=$(STD) : $(words $(GNSS_SRC)) fichiers de c_port (options de c_port), 0 avertissement"; \
	done
# Adaptateur facultatif d'export local, hors de la diffusion des corrections.
ALL_C += tools/mh_export_journal.c
$(B)/mh-export-journal: tools/mh_export_journal.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(HARDEN) $< $(LDHARDEN) -levent -ljansson -o $@
$(B)/mh-export-journal-san: tools/mh_export_journal.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< -levent -ljansson -o $@
.PHONY: essai-export-journal
check: essai-export-journal
essai-export-journal: $(B)/mh-export-journal-san
	$(PYTHON) -I tests/essai_export_journal.py --c $(B)/mh-export-journal-san


clean:
	rm -rf $(B)

# Durée du journal de vbsd (propre au hub C) : essais unitaires (réglage, journal.conf lu comme
# tiers/vbsd/journal.sh, écriture atomique, noms et dates des fichiers), sous assainisseurs et
# sous valgrind ; lecture et purge du journal sans lancer le moteur externe ; de bout en
# bout : le hub écrit journal.conf, la purge du conteneur le lit et efface ce qui dépasse.
.PHONY: vbs-journal-unitaire vbs-journal-valgrind essai-vbs-journal essai-journal-conteneur
check: vbs-journal-unitaire essai-journal-conteneur essai-vbs-journal
valgrind: vbs-journal-valgrind
FUZZ_TARGETS += fuzz_vbs_journal
fuzz: $(B)/fuzz_vbs_journal
$(B)/fuzz_vbs_journal: fuzz/fuzz_vbs_journal.c $(VBSJ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(VBSJ_SRC) -ljansson -o $@
$(B)/test-vbs-journal-san: tests/test_vbs_journal.c $(VBSJ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_vbs_journal.c $(VBSJ_SRC) -ljansson -o $@
$(B)/test-vbs-journal-vg: tests/test_vbs_journal.c $(VBSJ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_vbs_journal.c $(VBSJ_SRC) -ljansson -o $@
vbs-journal-unitaire: $(B)/test-vbs-journal-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-vbs-journal-san
vbs-journal-valgrind: $(B)/test-vbs-journal-vg
	$(VG) $(B)/test-vbs-journal-vg
essai-journal-conteneur: ../../tiers/vbsd/journal.sh ../../tiers/vbsd/essais/essai-journal.sh
	sh ../../tiers/vbsd/essais/essai-journal.sh
	node ../../scripts/test-hub-vbs-journal-ui.cjs
essai-vbs-journal: $(B)/mh-backoffice-san ../../tiers/vbsd/journal.sh
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_journal.py --c $(B)/mh-backoffice-san
ALL_C += tests/test_vbs_journal.c

# Zones de vbsd (propre au hub C, éteint par défaut) : essais unitaires (règles du fichier de la
# fiche d'interface, noms des tuiles de zone, ligne de --decide), sous assainisseurs et valgrind ;
# essai du conteneur (entrypoint.sh avec un faux vbsd : appliqué, refusé, vbsd sans --zones) ; de
# bout en bout : réglage, fichier écrit, journal, --zones passé à --decide, noms de tuiles lus.
.PHONY: vbs-zones-unitaire vbs-zones-valgrind essai-vbs-zones essai-zones-conteneur
check: vbs-zones-unitaire essai-vbs-zones
valgrind: vbs-zones-valgrind
FUZZ_TARGETS += fuzz_vbs_zones
fuzz: $(B)/fuzz_vbs_zones
$(B)/fuzz_vbs_zones: fuzz/fuzz_vbs_zones.c $(VBSZ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(VBSZ_SRC) -ljansson -lm -o $@
# Tracé de chaque pays pour une zone (vigie/vbs-trace.js), relu par le contrôle C du hub.
.PHONY: test-vbs-trace
check: test-vbs-trace
$(B)/relire-zones-san: tests/relire_zones.c $(VBSZ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/relire_zones.c $(VBSZ_SRC) -ljansson -lm -o $@
test-vbs-trace: $(B)/relire-zones-san
	node tests/test_vbs_trace.cjs --zones $(B)/traces-pays.txt
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/relire-zones-san $(B)/traces-pays.txt
$(B)/test-vbs-zones-san: tests/test_vbs_zones.c $(VBSZ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_vbs_zones.c $(VBSZ_SRC) -ljansson -lm -o $@
$(B)/test-vbs-zones-vg: tests/test_vbs_zones.c $(VBSZ_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_vbs_zones.c $(VBSZ_SRC) -ljansson -lm -o $@
vbs-zones-unitaire: $(B)/test-vbs-zones-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-vbs-zones-san
vbs-zones-valgrind: $(B)/test-vbs-zones-vg
	$(VG) $(B)/test-vbs-zones-vg
essai-zones-conteneur:
	node ../../scripts/test-hub-vbs-zones-ui.cjs
essai-vbs-zones: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_zones.py --c $(B)/mh-backoffice-san
ALL_C += tests/test_vbs_zones.c
# Un fichier par domaine de données (sources, essais), inclus en dernier.
include $(sort $(wildcard mk/*.mk))
# Après les fragments : leurs cibles, ajoutées à FUZZ_TARGETS, sont construites aussi.
fuzz: $(addprefix $(B)/,$(FUZZ_TARGETS))

# Sans hub Rust (sortie du Rust, étape 1 : docs/hub-c/sortie-du-rust.md). Les oracles Rust
# (oracle*/Cargo.toml) dépendent de crates/hub : sans lui, ils ne se construisent pas.
#  - Cibles de `make valgrind` qui comparent aussi à l'oracle GNSS : leurs lignes qui lancent
#    l'oracle écrivent « SAUTÉ » (tools/sans_oracle.sh), les autres (essais C sous valgrind)
#    tournent normalement. Avec EXIGER_RUST=1, rien n'est sauté : l'oracle manquant fait échouer.
#  - Cibles qui ne font que comparer au Rust : échec clair, jamais de réussite muette.
# « private » : les prérequis (programmes C à construire) gardent l'interpréteur normal.
# Plus aucune depuis l'étape 7 (docs/hub-c/sortie-du-rust.md) : toutes rejouent le gel du Rust
# (CIBLES_GEL_EFFETS) ; le mécanisme reste pour une cible future.
CIBLES_VALGRIND_ORACLE =
# Côté Rust figé avec ses effets (étape 6, tools/rust_fige.py) : ces cibles comparent le C à ce que
# le Rust a rendu ET écrit (fichiers, sorties, lignes en base, trames publiées), relevé cas par cas
# dans $(REF_RUST)/oracle-effets/<cible>.json.gz ; sans le Rust, elles rejouent le gel (jamais
# sautées). « make oracle-effets-figer » (Rust présent, oracle construit) refait le gel ; les
# exemples Rust (EX_SSR_CORPUS, EX_DIAG_AR, EX_DIAG_BN : cargo build --release --examples) doivent
# être construits avant. Un regel se fait deux fois (RUST_FIGE_JEU=autre dossier) : fichiers identiques.
CIBLES_GEL_EFFETS = valgrind-gnss-sim valgrind-exemples valgrind-diag valgrind-gnss-ppp valgrind-survey \
  valgrind-ginan-sync valgrind-rtk valgrind-ssr valgrind-ppp-live valgrind-sim-flotte \
  valgrind-gnss-sim-net
$(CIBLES_GEL_EFFETS): export RUST_FIGE_JEU = $(abspath $(REF_RUST))/oracle-effets
.PHONY: oracle-effets-figer
oracle-effets-figer:
	@$(call exiger_rust,$@)
	$(MAKE) oracle-gnss
	rm -rf $(REF_RUST)/oracle-effets
	set -e; for c in $(CIBLES_GEL_EFFETS); do $(MAKE) $$c RUST_FIGE_ENREGISTRER=1; done
	$(PYTHON) -I tools/reference_rust.py lisez-moi $(REF_RUST)/oracle-effets \
	  --commande "make -C c/rtkc-hub oracle-effets-figer" --commit "$$(git rev-parse HEAD)" \
	  --note "Côté Rust (oracle GNSS, exemples Rust) de $(CIBLES_GEL_EFFETS) : codes, sorties et effets (fichiers, lignes, trames), rejoués par tools/rust_fige.py."
export RUST_FIGE_ENREGISTRER
.PHONY: rust-fige-check
check: rust-fige-check
rust-fige-check:
	$(PYTHON) -I tools/essai_rust_fige.py
CIBLES_COMPARE_RUST = compare compare-exemples compare-diag compare-ginan-sync compare-ginan \
  compare-gnss-sim compare-gnss-sim-net compare-caster-factice compare-ppp compare-rtk \
  compare-sim-flotte compare-sim-scenarios compare-ssr compare-survey compare-ppp-live \
  compare-gnss-ppp compare-frontal-service compare-host compare-transform-service \
  compare-qc-service compare-gnss
# valgrind-sim-scenarios relit les échanges publiés ligne par ligne avec tools/oracle_fige.py.
# « make oracle-gnss-figer » (Rust présent, oracle construit) refait les enregistrements. Les autres
# cibles qui parlent à l'oracle GNSS rejouent le gel de leurs effets (CIBLES_GEL_EFFETS).
ORACLE_GNSS_REEL := $(ORACLE_GNSS)
CIBLES_ORACLE_FIGE = valgrind-sim-scenarios
$(CIBLES_ORACLE_FIGE): ORACLE_GNSS = $(CURDIR)/tools/oracle_fige.py
$(CIBLES_ORACLE_FIGE): export ORACLE_FIGE = $(abspath $(REF_RUST))/oracle-gnss/$@
export ORACLE_FIGE_VRAI
.PHONY: oracle-gnss-figer oracle-fige-check
check: oracle-fige-check
oracle-fige-check:
	$(PYTHON) -I tools/essai_oracle_fige.py
oracle-gnss-figer:
	@$(call exiger_rust,$@)
	$(MAKE) oracle-gnss
	rm -rf $(REF_RUST)/oracle-gnss
	set -e; for c in $(CIBLES_ORACLE_FIGE); do $(MAKE) $$c ORACLE_FIGE_VRAI=$(abspath $(ORACLE_GNSS_REEL)); done
	$(PYTHON) -I tools/reference_rust.py lisez-moi $(REF_RUST)/oracle-gnss \
	  --commande "make -C c/rtkc-hub oracle-gnss-figer" --commit "$$(git rev-parse HEAD)" \
	  --note "Échanges avec hub-gnss-oracle de $(CIBLES_ORACLE_FIGE), rejoués par tools/oracle_fige.py."
ifeq ($(HUB_RUST_PRESENT),)
ifeq ($(EXIGER_RUST),)
$(CIBLES_VALGRIND_ORACLE): private SHELL := $(CURDIR)/tools/sans_oracle.sh
$(CIBLES_VALGRIND_ORACLE): private .SHELLFLAGS = sauter $@ $(ORACLE_GNSS) -c
endif
$(CIBLES_COMPARE_RUST): private SHELL := $(CURDIR)/tools/sans_oracle.sh
$(CIBLES_COMPARE_RUST): private .SHELLFLAGS = exiger $@ - -c
endif

# Interrupteur du VBS (propre au hub C ; éteint par défaut, VBS_ENABLE comme valeur de départ) :
# essai du conteneur (entrypoint.sh avec un faux vbsd : éteint, allumé, éteint à nouveau, sans
# marqueur, vbsd qui s'arrête seul) ; de bout en bout : réglage, journal, sourcetable, marqueur
# actif.conf, cache relu en 10 s au plus, compatibilité VBS_ENABLE=1.
.PHONY: essai-vbs-actif essai-vbs-administration
check: essai-vbs-actif essai-vbs-administration
ALL_C += tests/test_vbs_reprise.c
$(B)/test-vbs-reprise-san: tests/test_vbs_reprise.c $(TEST_POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(TEST_POLLER_SRC) $(HUB_LIBS) -o $@

essai-vbs-administration: $(B)/mh-backoffice-san $(B)/test-vbs-reprise-san $(B)/mh-qc-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_administration.py --c $(B)/mh-backoffice-san --boucle $(B)/test-vbs-reprise-san --qc $(B)/mh-qc-san
essai-vbs-actif: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_actif.py --c $(B)/mh-backoffice-san
# Bloc « vbs: » du caster suivi par l'interrupteur (propre au hub C) : vrai caster C23 (CASTER, comme
# essai-comptes-rovers), vrai entrypoint du conteneur du caster, faux vbsd. VBS éteint : aucun essai
# de vbsd, même d'un rover NEAR dans la fenêtre ; allumé : bloc écrit et caster rechargé sans
# redémarrage ; mh-poller remet le bloc après un redémarrage du caster.
.PHONY: essai-vbs-caster
essai-vbs-caster: caster-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_vbs_caster.py --c $(B)/mh-backoffice-san \
	  --poller $(B)/mh-poller-san --caster $(CASTER)
