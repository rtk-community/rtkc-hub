# Hub RTK Community en C.
#
#   make              mh-backoffice (serveur) + outils de mh_auth (-O2, avertissements = erreurs)
#   make normes       tout compiler en C23 sans avertissement avec gcc 14 ET clang 18
#   make check        tous les essais unitaires sous AddressSanitizer + UndefinedBehaviorSanitizer
#   make              … et mh-hubctl (outil d'exploitation, bin/hubctl.rs)
#   make valgrind     les mêmes essais, compilés sans assainisseurs, sous valgrind (fuites comprises,
#                     code 99 à la moindre erreur)
#   make fuzz         fuzzing libFuzzer (FUZZ_SECONDS par cible, 60 par défaut)
#   make banc         banc de comparaison Rust/C (RUST=binaire backoffice du hub Rust)
#   make essai-corps  essais de sécurité de la lecture du corps des requêtes (banc préparé)
#   make essai-bascule  routes du contrôle de bascule, hub C seul sur une base jetable
#   make routes       régénère src/routes_table.c depuis crates/hub/src/api/mod.rs
#   make routes-check vérifie que src/routes_table.c suit le routeur Rust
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
# Norme unique C23 (décision du 20/11/2026) : gcc 14 (gcc 13 ne connaît que c2x) et clang 18.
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
VERSION := $(shell sed -n 's/^version = "\(.*\)"/\1/p' ../../Cargo.toml | head -1)

STD     = c23
# -ffp-contract=off : aucune fusion multiplication-addition implicite (calculs GNSS identiques au
# bit près au Rust, qui n'en fait jamais implicitement).
WARN    = -std=$(STD) -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
          -Wsign-conversion -Wvla -Walloca -Wstrict-prototypes -Wformat=2 -Werror -ffp-contract=off
HARDEN  = -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE
LDHARDEN = -pie -Wl,-z,relro,-z,now
CFLAGS  ?= -O2 -g
# En-têtes des bibliothèques en -isystem : leurs propres écarts ne baissent pas nos options.
CPPFLAGS += -Iinclude -Isrc -I../../c_port/include -isystem /usr/include/postgresql -DMH_VERSION='"$(VERSION)"'
LIBS    = -largon2 -ljansson -lcrypto
HUB_LIBS = -levent_openssl -levent_pthreads -levent -lssl -lcrypto -lpq -ljansson -largon2 -lz -lpthread -lm
SAN     = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

# mh_auth (preuve de faisabilité, phase 1)
SRC     = src/auth.c src/b64.c
HDR     = include/mh_auth.h src/b64.h src/mh_common.h
# Socle (étape 0) : bibliothèque sans réseau ni base (fuzzable) + serveur.
CORE_SRC = src/buf.c src/http.c src/garde.c src/config.c src/log.c src/text.c src/resp.c \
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
HUB_SRC  = $(SRC) $(CORE_SRC) src/db.c src/migrate.c src/mapi.c src/server.c src/routes_core.c \
           src/quotas.c src/mfa.c src/comptes.c src/routes_comptes.c src/routes_users.c src/bootstrap.c src/premier_mdp.c src/qr.c src/mail.c src/castercfg.c src/prive.c src/routes_caster.c src/routes_bases.c src/routes_bases_w.c src/routes_sessions.c src/routes_ws.c src/fond.c src/query.c \
           src/outils_routes.c src/routes_series.c src/routes_stats.c src/routes_rovers.c src/vpn.c src/routes_vpn.c src/routes_register.c src/routes_static.c src/statics_carte.c src/routes_rover_apps.c src/routes_probes.c src/routes_vbs.c src/vbs.c src/journal.c src/ntrip.c src/rtcm_inspect.c src/routes_inspect.c src/routes_agent.c src/agent_auth.c src/routes_decipede.c src/routes_station_tokens.c src/routes_rover_public.c src/rover_bases.c src/pem.c src/tls.c src/station.c src/routes_station.c src/routes_station_w.c src/routes_station_advice.c src/advice.c src/routes_enrol.c src/routes_pairing.c src/routes_rover_devices.c \
           src/updates.c src/routes_updates.c src/routes_updates_st.c src/routes_receivers.c src/routes_rover_events.c src/routes_reports.c src/routes_search.c src/routes_decipede_fw.c src/fleet.c src/fleet_db.c $(CPORT_SRC) \
           src/routes_public_casters.c src/fenetres.c src/routes_maintenance.c src/csp.c src/csp_releve.c src/routes_securite.c src/conservation.c src/conservation_db.c src/routes_conservation.c src/bascule.c src/routes_bascule.c src/dns.c src/routes_dns.c src/local_ctl.c src/host.c src/routes_host.c src/routes_resources.c \
           src/markdown.c src/routes_help.c src/notify.c src/ai.c src/frontal.c src/frontal_fond.c \
           src/transform.c src/routes_engine.c src/routes_ssr.c src/sourcetable.c src/antex.c src/routes_survey.c src/watch.c src/position_auto.c src/engine_pur.c \
           src/rover_gw.c src/rover_gga.c src/rover_ws.c src/routes_rover_ws.c src/archive.c src/rinex_outils.c src/routes_rover_rinex.c src/ppk.c src/routes_rover_ppk.c src/gz.c src/routes_rinex_portal.c src/securite_demarrage.c \
           src/rover_type.c src/srtm.c src/routes_rovers_mouvement.c \
           src/rover_messages.c src/routes_rover_messages.c \
           src/age_corrections.c src/routes_age_corrections.c \
           src/main.c
# Données des pages Vigie (propres au hub C) : routes src/donnees_*.c, collectes src/collecte_*.c.
HUB_SRC += $(wildcard src/donnees_*.c src/collecte_*.c)
# Vigie du VBS (propre au hub C, données de la maquette Vigie, chantier 19 ; réglage éteint par
# défaut) : décisions de vbsd par cellule. Bloc à part, pour ne pas toucher aux listes communes.
VBSV_SRC = src/vbs_vigie.c ../../c_port/src/gc_geo.c
HUB_SRC += src/vbs_vigie.c src/routes_vbs_vigie.c
HUB_HDR  = $(HDR) $(wildcard src/*.h)
B       = build
# Durée du journal de vbsd (propre au hub C ; journal.conf lu par le conteneur de vbsd). Bloc à
# part, pour ne pas toucher aux listes communes ; le reste est en fin de fichier.
VBSJ_SRC = src/vbs_journal.c
HUB_SRC += src/vbs_journal.c src/routes_vbs_journal.c
# Zones de vbsd (propre au hub C ; zones.txt lu par vbsd --zones au démarrage). Le reste en fin de fichier.
VBSZ_SRC = src/vbs_zones.c
HUB_SRC += src/vbs_zones.c src/routes_vbs_zones.c
# Données des bases pour les maquettes Vigie (propres au hub C) : sources, essais, fuzz.
include bases_vigie.mk

.PHONY: essai-rovers-mouvement verif-csp essai-image csp-check essai-premier-mdp essai-journaux-d4 essai-conservation essai-corps essai-bascule essai-contre-pression verif-integration verif-hub-complet verif-station-autonome verif-station-chaine verif-chaine-corrections oracle-frontal compare-frontal compare-frontal-service compare-host oracle-tls compare-tls oracle-qc compare-qc compare-qc-service valgrind oracle-markdown compare-markdown markdown-tables oracle-gnss compare-gnss pages pages-check sql-rust sql-rust-check all check fuzz compare oracle clean banc routes routes-check sql-check normes essai-smtp-tls oracle-transform compare-transform compare-transform-service mcp-tools mcp-tools-check compare-mcp banc-controle verif-dir-check essai-retrait-messages essai-age-corrections essai-descripteurs essai-depot-role essai-passerelle-ws essai-appels-sortants essai-fichiers-partages

all: $(B)/mh-backoffice $(B)/mh-mcp $(B)/mh-poller $(B)/mh-transform $(B)/mh-hubctl $(B)/mh-qc $(B)/mh-host $(B)/mh-auth-cli $(B)/libmhauth.a

$(B):
	mkdir -p $(B)

$(B)/%.o: src/%.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) -c $< -o $@

$(B)/libmhauth.a: $(B)/auth.o $(B)/b64.o
	ar rcs $@ $^

CLI_SRC = src/vbs.c src/fleet.c src/watch.c src/chrono.c src/updates.c src/reports.c src/rovers.c src/query.c ../../c_port/src/gc_geo.c src/qr.c src/mfa.c src/buf.c src/text.c src/mail.c src/log.c src/http.c src/json.c \
          src/castercfg.c src/mapi.c src/db.c src/prive.c src/resp.c src/garde.c src/config.c
$(B)/mh-auth-cli: tools/mh_auth_cli.c $(CLI_SRC) $(B)/libmhauth.a
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) $(LDHARDEN) $< $(CLI_SRC) $(B)/libmhauth.a $(LIBS) $(HUB_LIBS) -o $@

# Les objets sont liés un à un, JAMAIS par une archive : les gestionnaires de routes sont des
# références « faibles » (routes_table.c), qu'une archive ne ferait pas extraire.
$(B)/mh-backoffice: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(HUB_SRC))) $(GNSS_LIB)
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@

# Audit de sécurité (P-01) : tête des réponses bornée dans les clients HTTP sortants (mapi.c,
# notify.c, dns.c), contre un faux serveur local hostile. Lié à tout le hub, sauf main.c.
HUB_SANS_MAIN = $(filter-out src/main.c,$(HUB_SRC))
$(B)/test-clients-http-san: tests/test_clients_http.c $(HUB_SANS_MAIN) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_clients_http.c $(HUB_SANS_MAIN) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-clients-http-vg: tests/test_clients_http.c $(HUB_SANS_MAIN) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_clients_http.c $(HUB_SANS_MAIN) $(GNSS_LIB) $(HUB_LIBS) -o $@

# Serveur compilé avec les assainisseurs : c'est lui que le banc compare au Rust.
$(B)/mh-backoffice-san: $(HUB_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(HUB_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@

# Archives du port C de gnss-codec et gnss-engine.
GNSS_OBJ = $(patsubst $(CPORT_DIR)/%.c,$(B)/gnss/%.o,$(GNSS_SRC))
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
POLLER_SRC = $(SRC) src/buf.c src/http.c src/garde.c src/config.c src/log.c src/text.c src/resp.c src/json.c \
             src/db.c src/mapi.c src/castercfg.c src/prive.c src/comptes.c src/quotas.c src/mail.c src/serde.c src/chrono.c src/reports.c \
             src/poller.c src/poller_main.c src/virtuels.c src/vbs.c src/journal.c src/vpn.c src/rovers.c src/query.c src/agent_auth.c src/fleet.c src/fleet_db.c src/watch.c src/watch_db.c src/conservation.c src/conservation_db.c src/notify.c src/rover_bases.c src/engine_pur.c src/rover_fond.c src/advice.c src/rover_gw.c $(CPORT_SRC)
POLLER_SRC += $(wildcard src/collecte_*.c)
$(B)/gc_%.o: ../../c_port/src/gc_%.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) $(CFLAGS) -c $< -o $@
$(B)/mh-poller: $(patsubst ../../c_port/src/%.c,$(B)/%.o,$(patsubst src/%.c,$(B)/%.o,$(POLLER_SRC)))
	$(CC) $(CFLAGS) $(LDHARDEN) $^ $(HUB_LIBS) -o $@
$(B)/mh-poller-san: $(POLLER_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(POLLER_SRC) $(HUB_LIBS) -o $@

# AC du hub et certificat 8443 (tls.c, tls.rs) : outil de comparaison avec l'oracle (oracle-tls).
TLS_SRC = src/tls.c src/pem.c src/b64.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c src/log.c
$(B)/mh-tls-cli: tools/mh_tls_cli.c $(TLS_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_tls_cli.c $(TLS_SRC) -ljansson -lssl -lcrypto -lm -o $@
# mh-host : agent serveur (bin/hub_host.rs) ; relevés de l'hôte (host_agent.c), inventaire du
# stockage (storage_inventory.c), baux de stockage. Rien n'est exécuté sur l'hôte.
HOST_AGENT_LIB = src/host_agent.c src/hostfs.c src/storage_inventory.c src/json.c src/http.c src/buf.c src/text.c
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
QC_CLI_SRC = src/qc.c src/sky.c src/ephstream.c src/archive.c src/archive_w.c src/gz.c src/chrono.c src/service_probe.c src/ntrip.c src/b64.c src/json.c src/http.c src/buf.c src/text.c $(CPORT_SRC)
$(B)/mh-qc-cli: tools/mh_qc_cli.c $(QC_CLI_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/mh_qc_cli.c $(QC_CLI_SRC) $(GNSS_LIB_SAN) -ljansson -levent -lssl -lcrypto -lz -lm -lpthread -o $@
# mh-transform : relais transformateur (bin/gnss_transform.rs) ; modules de mh-poller, plus
# les règles (transform.c), le client et la source NTRIP (ntrip.c) et c_port (gnss).
TRANSFORM_SRC = $(filter-out src/poller_main.c src/poller.c,$(POLLER_SRC)) src/transform_main.c src/transform.c src/ntrip.c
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
# La table des outils suit bin/mcp.rs (régénérée par `make mcp-tools`), sauf propose et help,
# corrigés en C (écart voulu : CORRIGES de tools/mcp_tools.py).
mcp-tools:
	$(PYTHON) -I tools/mcp_tools.py ../../crates/hub/src/bin/mcp.rs > src/mcp_tools.h
mcp-tools-check:
	$(PYTHON) -I tools/mcp_tools.py ../../crates/hub/src/bin/mcp.rs --check src/mcp_tools.h
# Comparaison en service : mh-mcp contre rtkc-mcp (RUST_MCP), faux hubs sur 127.0.0.1 puis
# vrai back-office Rust (RUST=…, PostgreSQL 16 dans son propre BANC_DIR).
RUST_MCP ?= $(or $(CARGO_TARGET_DIR),../../target)/debug/rtkc-mcp
compare-mcp: $(B)/mh-mcp-san
	$(PYTHON) -I tools/compare_mcp.py --rust $(RUST_MCP) --c $(B)/mh-mcp-san --backoffice $(RUST)

# mh-qc : contrôle qualité temps réel (bin/gnss_qc.rs) ; modules de mh-poller (alertes, position),
# plus l'analyse (qc.c, sky.c), le flux d'éphémérides, l'archive, les rovers de contrôle et le
# client et la source NTRIP, et c_port (gnss).
QC_MAIN_SRC = $(filter-out src/poller_main.c,$(POLLER_SRC)) src/qc_main.c src/qc.c src/sky.c src/ephstream.c \
              src/archive.c src/archive_w.c src/archive_log.c src/gz.c src/service_probe.c src/ntrip.c src/storage_lease.c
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
essai-smtp-tls: $(B)/mh-outil
	$(PYTHON) -I tools/essai_smtp_tls.py --outil $(B)/mh-outil

# Outil GNSS du banc (archive et journaux de rover simulés) et côté C de la comparaison avec
# l'oracle Rust des calculs GNSS (oracle-gnss) : assainisseurs compris.
GNSS_TOOL_SRC = src/archive.c src/gz.c src/ppk.c src/json.c src/rinex_outils.c src/rover_gga.c src/buf.c src/http.c src/chrono.c src/text.c src/engine_pur.c src/sourcetable.c src/antex.c $(CPORT_SRC)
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
$(B)/test-bascule-san: tests/test_bascule.c $(BASCULE_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_bascule.c $(BASCULE_TEST_SRC) -o $@

# Mot de passe généré au premier démarrage (premier_mdp.c, propre au hub C ; audit de conservation,
# décision D5) : fichier privé en 0600, jamais suivi par un lien, effacé sans reste.
$(B)/test-premier-mdp-san: tests/test_premier_mdp.c src/premier_mdp.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_premier_mdp.c src/premier_mdp.c -o $@

# Analyse des adresses de mise à jour (maj_adresse.c, propre au hub C ; mission 31, étape 1 de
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
CSP_TEST_SRC = src/csp.c src/resp.c src/buf.c src/b64.c src/log.c src/json.c src/http.c src/auth.c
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
$(B)/test-dns-san: tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/http.c \
	  -levent_openssl -levent_pthreads -levent -lssl -lcrypto -ljansson -lpthread -lm -o $@

# Rendu Markdown (src/markdown.c) : essais unitaires et outil de comparaison avec l'oracle.
MD_SRC = src/markdown.c src/text.c src/buf.c
$(B)/test-markdown-san: tests/test_markdown.c $(MD_SRC) src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_markdown.c $(MD_SRC) src/http.c -o $@
$(B)/md-cli-san: tools/md_cli.c $(MD_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tools/md_cli.c $(MD_SRC) -o $@


check: $(B)/test-srtm-san $(B)/test-rover-type-san $(B)/test-clients-http-san $(B)/test-carte-san $(B)/test-csp-san $(B)/test-csp-releve-san $(B)/test-conservation-san csp-check $(B)/test-virtuels-san $(B)/test-fenetres-san $(B)/test-bascule-san $(B)/test-premier-mdp-san $(B)/test-maj-adresse-san $(B)/mh-backoffice-san $(B)/test-auth-san $(B)/test-socle-san $(B)/test-poller-san $(B)/test-dns-san $(B)/test-markdown-san $(B)/test-qc-san $(B)/test-sky-san $(B)/test-archive-san $(B)/test-host-san $(B)/test-service-probe-san $(B)/test-tls-san sql-check sql-rust-check routes-check pages-check verif-dir-check banc-controle $(B)/test-transform-san $(B)/test-hubctl-san $(B)/test-mcp-san mcp-tools-check $(B)/test-frontal-san $(B)/test-position-auto-san vigie-check $(B)/test-rover-messages-san $(B)/test-age-corrections-san $(B)/test-mail-smtp-san $(B)/test-qc-demarrage-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-carte-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-csp-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-csp-releve-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-conservation-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-rover-type-san ../../crates/hub/static/geo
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
	$(MAKE) essai-bascule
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
	$(MAKE) essai-journaux-d4
	$(MAKE) essai-conservation
	$(MAKE) essai-bases-vigie
	$(MAKE) essai-rovers-mouvement
	$(MAKE) essai-retrait-messages
	$(MAKE) essai-age-corrections
	$(MAKE) test-donnees essai-donnees

# Mêmes essais sous valgrind : compilés sans assainisseurs (-O1 -g), toute erreur et toute fuite
# (--errors-for-leak-kinds=all) font échouer.
VG      = valgrind --leak-check=full --errors-for-leak-kinds=all --error-exitcode=99 -q
VGFLAGS = -O1 -g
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
$(B)/test-fenetres-vg: tests/test_fenetres.c $(FENETRES_TEST_SRC) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_fenetres.c $(FENETRES_TEST_SRC) -ljansson -lcrypto -lm -o $@
$(B)/test-dns-vg: tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/http.c $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_dns.c src/dns.c src/json.c src/b64.c src/buf.c src/http.c \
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

valgrind: $(B)/test-srtm-vg $(B)/test-rover-type-vg $(B)/test-clients-http-vg $(B)/test-carte-vg $(B)/test-csp-vg $(B)/test-csp-releve-vg $(B)/test-conservation-vg $(B)/test-virtuels-vg $(B)/test-fenetres-vg $(B)/test-bascule-vg $(B)/test-premier-mdp-vg $(B)/test-maj-adresse-vg $(B)/test-mcp-vg $(B)/test-auth-vg $(B)/test-socle-vg $(B)/test-poller-vg $(B)/test-dns-vg $(B)/test-markdown-vg $(B)/test-qc-vg $(B)/test-sky-vg $(B)/test-archive-vg $(B)/test-host-vg $(B)/test-service-probe-vg $(B)/test-tls-vg $(B)/test-transform-vg $(B)/test-hubctl-vg $(B)/test-frontal-vg $(B)/test-position-auto-vg vigie-valgrind $(B)/test-rover-messages-vg $(B)/test-age-corrections-vg $(B)/test-mail-smtp-vg $(B)/test-qc-demarrage-vg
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
	$(VG) $(B)/test-carte-vg
	$(VG) $(B)/test-csp-vg
	$(VG) $(B)/test-csp-releve-vg
	$(VG) $(B)/test-conservation-vg
	$(VG) $(B)/test-rover-type-vg ../../crates/hub/static/geo
	$(VG) $(B)/test-srtm-vg tests/donnees/srtm
	$(VG) $(B)/test-rover-messages-vg
	$(VG) $(B)/test-age-corrections-vg
	$(VG) $(B)/test-virtuels-vg
	$(VG) $(B)/test-fenetres-vg
	$(VG) $(B)/test-premier-mdp-vg
	$(VG) $(B)/test-maj-adresse-vg
	$(VG) $(B)/test-mail-smtp-vg
	$(VG) $(B)/test-bascule-vg ../../deploy/bascule/controle-bascule.sh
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
FUZZ_TARGETS = fuzz_csp fuzz_csp_releve fuzz_conservation fuzz_jwt fuzz_phc fuzz_misc fuzz_http fuzz_serde fuzz_qr fuzz_mail fuzz_json fuzz_castercfg fuzz_query fuzz_net fuzz_virtuels fuzz_bascule fuzz_ws fuzz_station fuzz_updates fuzz_fleet fuzz_dns fuzz_hote fuzz_markdown fuzz_rover_ws fuzz_rinex fuzz_rtcm fuzz_vbs fuzz_ai fuzz_engine fuzz_qc fuzz_sky fuzz_archive fuzz_probe fuzz_transform fuzz_hubctl fuzz_host fuzz_tls fuzz_frontal fuzz_mcp fuzz_position_auto fuzz_premier_mdp fuzz_maj_adresse fuzz_securite_demarrage $(VIGIE_FUZZ) fuzz_rover_type fuzz_srtm fuzz_rover_messages fuzz_age_corrections
FUZZ_TARGETS += fuzz_vbs_vigie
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
$(B)/fuzz_json: fuzz/fuzz_json.c src/json.c src/http.c src/buf.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/json.c src/http.c src/buf.c -ljansson -lm -o $@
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
$(B)/fuzz_ws: fuzz/fuzz_ws.c src/ws.c src/buf.c src/http.c $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< src/ws.c src/buf.c src/http.c -lcrypto -o $@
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
RINEX_FUZZ_SRC = src/archive.c src/ppk.c src/gz.c src/rinex_outils.c src/serde.c src/chrono.c src/reports.c src/json.c src/http.c src/buf.c src/text.c $(CPORT_SRC)
$(B)/fuzz_rinex: fuzz/fuzz_rinex.c $(RINEX_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(RINEX_FUZZ_SRC) $(GNSS_LIB_FUZZ) -ljansson -lcrypto -lz -lm -o $@
ENGINE_FUZZ_SRC = src/sourcetable.c src/engine_pur.c src/text.c src/buf.c src/http.c $(CPORT_SRC)
$(B)/fuzz_engine: fuzz/fuzz_engine.c $(ENGINE_FUZZ_SRC) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(ENGINE_FUZZ_SRC) $(GNSS_LIB_FUZZ) -levent_openssl -levent -lssl -lcrypto -ljansson -lm -o $@
HOTE_FUZZ_SRC = src/host.c src/local_ctl.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c
$(B)/fuzz_hote: fuzz/fuzz_hote.c $(HOTE_FUZZ_SRC) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(HOTE_FUZZ_SRC) -levent -ljansson -lcrypto -lm -o $@
DNS_FUZZ_SRC = src/dns.c src/json.c src/b64.c src/buf.c src/http.c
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
ARCH_FUZZ_SRC = src/ephstream.c src/archive.c src/archive_w.c src/gz.c src/chrono.c src/json.c src/http.c src/buf.c src/text.c ../../c_port/src/gc_geo.c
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
# hubctl : identifiants des baux (RTKC_STORAGE_DATASETS), réponse du contrôleur local relue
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
	@for t in $(FUZZ_DONNEES); do \
	  mkdir -p fuzz/corpus/$$t; \
	  echo "== $$t ($(FUZZ_SECONDS) s)"; \
	  $(B)/$$t -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	    -print_final_stats=1 fuzz/corpus/$$t fuzz/seeds/$$t 2>&1 | \
	    grep -E 'stat::number_of_executed_units|ERROR|SUMMARY|Done' ; \
	  test $${PIPESTATUS[0]} -eq 0 || exit 1; \
	done

fuzz: $(addprefix $(B)/,$(FUZZ_TARGETS))
	@for t in $(FUZZ_TARGETS); do \
	  mkdir -p fuzz/corpus/$$t; \
	  echo "== $$t ($(FUZZ_SECONDS) s)"; \
	  $(B)/$$t -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	    -print_final_stats=1 fuzz/corpus/$$t fuzz/seeds/$$t 2>&1 | \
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
	cd oracle-tls && cargo build --release --offline --locked

# Frontal public : oracle (oracle-frontal/, le vrai frontal.rs) et comparaison commande par commande
# (faux frontaux TLS et bruts sur 127.0.0.1 ; FRONTAL_N cas de verdict, FRONTAL_N/2 certificats).
FRONTAL_ORACLE ?= $(or $(CARGO_TARGET_DIR),oracle-frontal/target)/release/hub-frontal-oracle
FRONTAL_N ?= 4000
oracle-frontal:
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
	cd oracle-qc && cargo build --release --offline --locked

compare-qc: $(B)/mh-qc-cli $(B)/mh-gnss
	$(PYTHON) -I tools/compare_qc.py --oracle $(QC_ORACLE) --c $(B)/mh-qc-cli --n $(QC_CAS) \
	  --mh-gnss $(B)/mh-gnss --ciel $(QC_CIEL) --doublons $(QC_DOUBLONS) \
	  --eph $(QC_EPH) --archive $(QC_ARCHIVE) --sonde $(QC_SONDE) --mesure $(QC_MESURE) --tmp $(QC_TMP)

# Oracle du relais transformateur (oracle-transform/) et comparaison au bit près (TR_CAS cas).
TR_ORACLE ?= $(or $(CARGO_TARGET_DIR),oracle-transform/target)/release/hub-transform-oracle
TR_CAS ?= 40000
oracle-transform:
	cd oracle-transform && cargo build --release --offline --locked

compare-transform: $(B)/mh-transform-cli
	$(PYTHON) -I tools/compare_transform.py --oracle $(TR_ORACLE) --c $(B)/mh-transform-cli --n $(TR_CAS)

# Relais en service contre gnss-transform (RUST_TRANSFORM=binaire Rust), banc préparé (banc.py preparer).
RUST_TRANSFORM ?= $(or $(CARGO_TARGET_DIR),../../target)/debug/gnss-transform
compare-transform-service: $(B)/mh-transform-san
	$(PYTHON) -I tools/compare_transform_service.py --rust $(RUST_TRANSFORM) --c $(B)/mh-transform-san

# mh-qc en service contre gnss-qc (RUST_QC=binaire Rust), banc préparé (banc.py preparer).
RUST_QC ?= $(or $(CARGO_TARGET_DIR),../../target)/release/gnss-qc
compare-qc-service: $(B)/mh-qc-san $(B)/mh-gnss
	$(PYTHON) -I tools/compare_qc_service.py --rust $(RUST_QC) --c $(B)/mh-qc-san --mh-gnss $(B)/mh-gnss --tmp $(QC_TMP)

oracle-gnss:
	cd oracle-gnss && cargo build --release --offline --locked

compare-gnss: $(B)/mh-gnss
	$(PYTHON) -I tools/compare_gnss.py --oracle $(ORACLE_GNSS) --c $(B)/mh-gnss

# Contrôle du banc lui-même, sans hub ni base : la comparaison de la table traffic (cumul des
# minutes du scénario) ne voit pas d'écart dans un simple changement de minute, et en voit
# toujours un quand un compteur est faussé d'un côté.
banc-controle:
	$(PYTHON) -I banc/essai_cumul.py
	$(PYTHON) -I banc/essai_d4.py
	$(PYTHON) -I banc/essai_conservation_banc.py
	$(PYTHON) -I banc/essai_port_ferme.py

# Banc de comparaison : le hub C compilé avec les assainisseurs contre le hub Rust.
banc: banc-controle $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san $(B)/mh-outil $(B)/faux-caster $(B)/mh-gnss
	$(PYTHON) -I banc/banc.py preparer --rust $(RUST)
	BANC_ORACLE=$(wildcard $(ORACLE)) $(PYTHON) -I banc/banc.py comparer --rust $(RUST) --c $(B)/mh-backoffice-san $(SCENARIOS)

# Mot de passe généré au premier démarrage, de bout en bout (audit de conservation, décision D5) :
# le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1 ; le mot de passe doit
# être dans son fichier privé et nulle part ailleurs (journal, base), le fichier doit partir à la
# première connexion réussie de « admin ».
essai-premier-mdp: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_premier_mdp.py --c $(B)/mh-backoffice-san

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
# (ALL_C += tests/test_vbs_vigie.c : après la définition d'ALL_C, plus bas.)
.PHONY: vbs-vigie-unitaire vbs-vigie-valgrind essai-vbs-vigie
check: vbs-vigie-unitaire essai-vbs-vigie
valgrind: vbs-vigie-valgrind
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
essai-conservation: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_conservation.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san
	node ../../scripts/test-hub-conservation-ui.cjs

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
essai-retrait-messages: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_retrait_messages.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san

# Âge des corrections vu par les rovers (propre au hub C, éteint par défaut) : le hub C seul sur une
# base jetable ; éteint = réponses du Rust, rien de rangé ; allumé = médiane sur 24 h dans
# /stats/bases/{mp} et /vbs/stats, relevé horaire (mh-hubctl purge), purge au plafond ; éteindre
# vide l'historique.
essai-age-corrections: $(B)/mh-backoffice-san $(B)/mh-hubctl-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_age_corrections.py --c $(B)/mh-backoffice-san --hubctl $(B)/mh-hubctl-san

# Essais de sécurité de la lecture du corps des requêtes (audit de décembre 2026, H-01 à H-03) :
# limite du corps, dépôt volumineux refusé avant sa lecture, corps en morceaux décodé au fil de
# l'eau. Le hub C seul, sur une copie de la base modèle du banc (« make banc » ou « banc.py
# preparer » d'abord) ; mémoire et temps de calcul mesurés sur le programme sans assainisseur.
# Routes du contrôle de bascule (propres au hub C, fermées par défaut) : le hub C seul sur une
# base jetable (127.0.0.1), avec le script deploy/bascule/controle-bascule.sh qui relit ses réglages.
essai-bascule: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_bascule.py --c $(B)/mh-backoffice-san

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
verif-integration: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-hubctl-san $(B)/mh-outil $(B)/mh-gnss
	$(PYTHON) -I tools/verif_integration.py rejouer --rust $(RUST) --c $(B)/mh-backoffice-san $(if $(TABLEAU),--tableau $(TABLEAU)) $(ESSAIS)

# Politique de sécurité de contenu (audit F-09, propre au hub C) en service : hub Rust et deux hubs C
# (mode rapport, mode bloquant) côte à côte dans l'espace réseau privé ; parité des pages, en-têtes,
# empreintes recalculées hors du C, puis Chromium (Playwright, scripts/test-hub-csp.cjs) : aucune
# violation en mode bloquant, injections et mise en cadre refusées. CSP_OPTS=--sans-navigateur pour
# une machine sans Playwright.
# Fichiers de l'image du hub C (scripts/capacite/hub-c.Dockerfile) : la même arborescence, refaite
# sans Docker, suffit au hub pour démarrer et servir la charte et la police ; sans les polices,
# il refuse de démarrer.
essai-image: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_image_fichiers.py --c $(B)/mh-backoffice-san

verif-csp: $(B)/mh-backoffice-san $(B)/mh-poller-san
	$(PYTHON) -I tools/verif_csp.py --rust $(RUST) --c $(B)/mh-backoffice-san $(CSP_OPTS)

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
verif-hub-complet: caster-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-qc-san $(B)/mh-transform-san $(B)/mh-host-san $(B)/mh-mcp-san $(B)/mh-gnss
	$(PYTHON) -I tools/verif_hub_complet.py --rust-dir $(RUST_DIR) --c-dir $(B) --caster $(CASTER) $(if $(TEMOIN),--temoin)

# Vérification de bout en bout, étape 3, premier volet : la Station C autonome (sans hub ni caster
# RTK Community) à côté de la Station Rust. STATION_RUST, STATION_C : les deux exécutables.
STATION_RUST ?= $(dir $(RUST))rtkc-station
STATION_C ?= ../../c_port/build-station17/e2e-asan/rtkc-station
verif-station-autonome: $(B)/mh-gnss
	$(PYTHON) -I tools/verif_station.py autonome --rust $(STATION_RUST) --c $(STATION_C) $(if $(TEMOIN),--temoin)

# Étape 3, second volet : la Station C et le rover C avec le hub C et le vrai caster (appairage par la
# page locale de la Station, réglage de la télémétrie, flux de corrections jusqu'au rover, au client
# NTRIP et à la passerelle WebSocket, télémétrie), à côté de la même chaîne en Rust.
# ROVER_RUST, ROVER_C : les deux exécutables du rover.
ROVER_RUST ?= ../../espace-rover/target/debug/rtkc-rover
ROVER_C ?= ../../c_port/build-rover-asan/rtkc-rover
verif-station-chaine: caster-c23 $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/mh-qc-san $(B)/mh-transform-san $(B)/mh-host-san $(B)/mh-mcp-san $(B)/mh-gnss
	$(PYTHON) -I tools/verif_station_chaine.py --rust-dir $(abspath $(RUST_DIR)) --c-dir $(B) --caster $(abspath $(CASTER)) \
	  --station-rust $(abspath $(STATION_RUST)) --station-c $(abspath $(STATION_C)) \
	  --rover-rust $(abspath $(ROVER_RUST)) --rover-c $(abspath $(ROVER_C)) $(if $(TEMOIN),--temoin)

# Vérification de bout en bout, étape 4 : la chaîne complète des corrections. Récepteurs d'un réseau
# simulé rejoué → Station → caster → station virtuelle (gnss-vrs) → rover, et base la plus proche,
# en Rust et en C, sans hub. VRS_RUST, VRS_C : les deux gnss-vrs ; SIM : gnss-sim (réseau simulé).
VRS_RUST ?= $(dir $(RUST))gnss-vrs
VRS_C ?= ../../c_port/build/gnss-vrs
SIM ?= $(dir $(RUST))gnss-sim
verif-chaine-corrections: caster-c23
	$(PYTHON) -I tools/verif_chaine_corrections.py --sim $(abspath $(SIM)) --caster $(abspath $(CASTER)) \
	  --vrs-rust $(abspath $(VRS_RUST)) --vrs-c $(abspath $(VRS_C)) \
	  --station-rust $(abspath $(STATION_RUST)) --station-c $(abspath $(STATION_C)) \
	  --rover-rust $(abspath $(ROVER_RUST)) --rover-c $(abspath $(ROVER_C)) $(if $(TEMOIN),--temoin)

routes:
	$(PYTHON) -I tools/routes_rust.py ../../crates/hub > src/routes_table.c

routes-check:
	@$(PYTHON) -I tools/routes_rust.py ../../crates/hub | diff -q - src/routes_table.c >/dev/null \
	  || { echo "src/routes_table.c ne suit plus le routeur Rust : make routes"; exit 1; }

# Requêtes reprises du hub Rust (src/sql_rust.h) : texte identique à celui du Rust.
# Gabarits des pages HTML du hub Rust (format!) : src/pages_rust.h.
pages:
	$(PYTHON) -I tools/pages_rust.py ../../crates/hub/src > src/pages_rust.h

pages-check:
	@$(PYTHON) -I tools/pages_rust.py ../../crates/hub/src | diff -q - src/pages_rust.h >/dev/null \
	  || { echo "src/pages_rust.h ne suit plus le hub Rust : make pages"; exit 1; }
	@echo "pages-check : gabarits identiques au Rust"

sql-rust:
	$(PYTHON) -I tools/sql_rust_extract.py ../../crates/hub/src > src/sql_rust.h

sql-rust-check:
	@$(PYTHON) -I tools/sql_rust_extract.py ../../crates/hub/src | diff -q - src/sql_rust.h >/dev/null \
	  || { echo "src/sql_rust.h ne suit plus le hub Rust : make sql-rust"; exit 1; }
	@echo "sql-rust-check : $$(grep -c '^#define SQL_' src/sql_rust.h) requêtes identiques au Rust"

# Aucune requête construite à l'exécution : PQexec, PQexecParams et PQprepare ne sont appelés
# que dans db.c (macro mh_q, qui exige un littéral) ; db.c lui-même n'en construit pas.
sql-check:
	@! grep -nE 'PQexec(Params|Prepared)?\(|PQprepare\(' src/*.c | grep -v '^src/db.c:' \
	  || { echo "appel direct à libpq hors de src/db.c"; exit 1; }
	@! grep -nE 'mh_db_exec_\(' src/*.c | grep -vE '^src/db\.c:' \
	  || { echo "mh_db_exec_ appelé directement : passer par mh_q (littéral)"; exit 1; }
	@! grep -nE 'mh_db_exec_script\(' src/*.c | grep -vE '^src/(db|migrate)\.c:' \
	  || { echo "mh_db_exec_script réservé aux migrations"; exit 1; }
	@echo "sql-check : requêtes toutes littérales"

# Norme (décision du 20/11/2026) : C23 seul, -std=c23, sans compatibilité C17 (src/compat.h).
# Chaque fichier C est compilé par gcc 14 et par clang 18 : 0 avertissement attendu.
ALL_C = $(HUB_SRC) $(CORE_SRC) $(POLLER_SRC) $(QC_CLI_SRC) $(CPORT_SRC) src/poller.c src/poller_main.c tools/mh_auth_cli.c tools/faux_caster.c tools/getaddrinfo_lent.c tests/test_carte.c tests/test_csp.c tests/test_csp_releve.c tests/test_conservation.c tests/test_virtuels.c tests/test_fenetres.c tests/test_bascule.c tests/test_premier_mdp.c tests/test_maj_adresse.c src/maj_adresse.c tests/test_auth.c tests/test_socle.c tests/test_poller.c tests/test_dns.c tests/test_qc.c tests/test_sky.c tests/test_archive.c tests/test_service_probe.c tools/mh_auth_cli.c tools/mh_outil.c tools/mh_gnss.c tools/mh_qc_cli.c $(TRANSFORM_SRC) $(HUBCTL_SRC) $(QC_MAIN_SRC) tests/test_transform.c tools/mh_transform_cli.c tests/test_hubctl.c tests/test_host.c $(HOST_AGENT_SRC) tests/test_tls.c tools/mh_tls_cli.c tests/test_frontal.c tools/mh_frontal_cli.c tests/test_position_auto.c tests/test_rover_type.c tests/test_srtm.c tests/test_rover_messages.c tests/test_age_corrections.c tests/test_mail_smtp.c tests/test_qc_demarrage.c \
        tools/md_cli.c tests/test_markdown.c $(MCP_SRC) tests/test_mcp.c $(wildcard fuzz/*.c) $(VIGIE_C)
ALL_C += $(wildcard tests/test_donnees_*.c)
ALL_C += tests/test_vbs_vigie.c
NORMES_CC ?= gcc-14 clang-18
normes:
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

clean:
	rm -rf $(B)

# Durée du journal de vbsd (propre au hub C) : essais unitaires (réglage, journal.conf lu comme
# deploy/vbsd/journal.sh, écriture atomique, noms et dates des fichiers), sous assainisseurs et
# sous valgrind ; essai du conteneur (journal.sh et entrypoint.sh avec un faux vbsd) ; de bout en
# bout : le hub écrit journal.conf, la purge du conteneur le lit et efface ce qui dépasse.
.PHONY: vbs-journal-unitaire vbs-journal-valgrind essai-vbs-journal essai-journal-conteneur
check: vbs-journal-unitaire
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
essai-journal-conteneur:
	node ../../scripts/test-hub-vbs-journal-ui.cjs
essai-vbs-journal: $(B)/mh-backoffice-san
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
# Données des maquettes Vigie : un fichier par chantier (sources, essais), inclus en dernier.
include $(sort $(wildcard mk/*.mk))
