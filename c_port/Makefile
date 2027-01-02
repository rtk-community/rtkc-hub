# Port C23 de crates/gnss-codec (lot 1) et de crates/gnss-engine (lot 2, en cours).
#   make            bibliothèques + programmes d'essai (gcc-14 par défaut ; CC=clang pour clang 18)
#   make test       compile avec gcc-14 et clang en -std=c23, génère les corpus avec les oracles
#                   Rust (c_port/oracle, c_port/oracle-engine) puis compare
#   make asan       mêmes suites sous AddressSanitizer + UndefinedBehaviorSanitizer
#   make valgrind   mêmes suites sous valgrind (si installé)
#   make clean

CC      ?= gcc-14
ifeq ($(origin CC),default)
CC      := gcc-14
endif
# Norme unique : C23 (voir include/c_port/compat.h pour le sous-ensemble utilisé).
CSTD    := c23
WARN    := -std=$(CSTD) -Wall -Wextra -Wpedantic -Werror
# -ffp-contract=off : aucune fusion multiplication-addition implicite, pour l'égalité au bit
# près avec le Rust (qui n'en fait jamais implicitement ; les FMA voulues sont écrites fma()).
OPT     ?= -O2
CFLAGS  += $(WARN) $(OPT) -ffp-contract=off -Iinclude $(EXTRA_CFLAGS)
LDLIBS  += -lm

BUILD   ?= build
# ---- gnss-codec ----
# gc_rtcm_full.c (decode_full_json, JSON par jansson) ne sert qu'au hub C (c/rtkc-hub) :
# hors de libgnss_codec.a, qui reste sans dépendance externe (cibles « *-full » plus bas).
SRCS    := $(filter-out src/gc_rtcm_full.c,$(wildcard src/*.c))
OBJS    := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(SRCS))
# test_fma.c a son propre programme (cible test-fma) : il ne va pas dans test_parity.
TSRCS   := $(filter-out tests/test_fma.c,$(wildcard tests/*.c))
TOBJS   := $(patsubst tests/%.c,$(BUILD)/tobj/%.o,$(TSRCS))
LIB     := $(BUILD)/libgnss_codec.a
TEST    := $(BUILD)/test_parity
HDRS    := $(wildcard include/gnss_codec/*.h include/gc_test/*.h include/c_port/*.h)
# ---- gnss-engine ----
ESRCS   := $(wildcard engine/src/*.c)
EOBJS   := $(patsubst engine/src/%.c,$(BUILD)/eobj/%.o,$(ESRCS))
ETSRCS  := $(wildcard engine/tests/*.c)
ETOBJS  := $(patsubst engine/tests/%.c,$(BUILD)/etobj/%.o,$(ETSRCS)) $(BUILD)/tobj/harness.o
ELIB    := $(BUILD)/libgnss_engine.a
ETEST   := $(BUILD)/test_engine
EHDRS   := $(HDRS) $(wildcard include/gnss_engine/*.h include/ge_test/*.h engine/src/*.h)

# ---- gnss-vrs (lot 3) ----
VSRCS   := $(wildcard vrs/src/*.c)
VOBJS   := $(patsubst vrs/src/%.c,$(BUILD)/vobj/%.o,$(VSRCS))
VTSRCS  := $(wildcard vrs/tests/*.c)
VTOBJS  := $(patsubst vrs/tests/%.c,$(BUILD)/vtobj/%.o,$(VTSRCS)) $(BUILD)/tobj/harness.o
VLIB    := $(BUILD)/libgnss_vrs.a
VTEST   := $(BUILD)/test_vrs
VHDRS   := $(EHDRS) $(wildcard include/gnss_vrs/*.h vrs/src/*.h)
# Lot 3b : l'exécutable gnss-vrs (mêmes commandes que crates/gnss-vrs/src/bin/gnss-vrs.rs).
# Réseau du service (contrat du caster) : libevent 2.1 (REGLES.md § 3).
VBIN    := $(BUILD)/gnss-vrs
VLIBS   := -levent_extra -levent_core

CARGO_TARGET_DIR ?= $(CURDIR)/oracle/target
export CARGO_TARGET_DIR
CORPUS  := $(BUILD)/corpus.txt
ECORPUS := $(BUILD)/corpus-engine.txt
ECORPUS_RUST := $(BUILD)/corpus-engine-rust.txt
ORACLE  := $(CARGO_TARGET_DIR)/release/gnss-codec-oracle
EORACLE := $(CARGO_TARGET_DIR)/release/gnss-engine-oracle
VCORPUS := $(BUILD)/corpus-vrs.txt
VORACLE := $(CARGO_TARGET_DIR)/release/gnss-vrs-oracle

.PHONY: all test asan valgrind clean oracle corpus normes fuzz fuzz-moteur fuzz-vrs jeux banc-commandes banc-reseau banc-repetition

all: $(LIB) $(TEST) $(ELIB) $(ETEST) $(ETEST)-rust $(VLIB) $(VTEST) $(VBIN)

$(BUILD)/obj/%.o: src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/tobj/%.o: tests/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Isoler VFPv4 dans un seul objet. Le reste du programme fonctionne aussi sur Cortex-A9.
$(BUILD)/eobj/cp_fma_arm.o: engine/src/cp_fma_arm.c $(EHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(if $(filter arm%,$(shell $(CC) $(CFLAGS) -dumpmachine)),-mfpu=vfpv4-d16) -c $< -o $@

$(BUILD)/eobj/%.o: engine/src/%.c $(EHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/etobj/%.o: engine/tests/%.c $(EHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/vobj/%.o: vrs/src/%.c $(VHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/vtobj/%.o: vrs/tests/%.c $(VHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/vbobj/%.o: vrs/bin/%.c $(VHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(VBIN): $(BUILD)/vbobj/gnss_vrs.o $(VLIB) $(ELIB) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(VLIB) $(ELIB) $(LIB) $(VLIBS) $(LDLIBS) -o $@

$(VLIB): $(VOBJS)
	@rm -f $@
	ar rcs $@ $^

$(VTEST): $(VTOBJS) $(VLIB) $(ELIB) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $(VTOBJS) $(VLIB) $(ELIB) $(LIB) $(VLIBS) $(LDLIBS) -o $@

$(LIB): $(OBJS)
	@rm -f $@
	ar rcs $@ $^

$(ELIB): $(EOBJS)
	@rm -f $@
	ar rcs $@ $^

$(TEST): $(TOBJS) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $(TOBJS) $(LIB) $(LDLIBS) -o $@

# Le moteur essayé avec les conventions SSR du Rust, pour rejouer aussi les cas que la norme ne sait pas dire : les
# quatre fonctions de engine/tests/rust/conventions.c prennent la place de celles du codec, à l'édition de liens.
CONVENTIONS := gc_igs_signal gc_igs_signal_indicator gc_ssr_reference_offset_s gc_igs_iod
$(BUILD)/rust/gc_ssr.o: src/gc_ssr.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fPIC $(if $(findstring gcc,$(CC)),-fsemantic-interposition,-fno-inline) -c $< -o $@
	objcopy $(foreach f,$(CONVENTIONS),--weaken-symbol=$(f)) $@
$(ETEST)-rust: engine/tests/rust/conventions.c $(BUILD)/rust/gc_ssr.o $(ETOBJS) $(ELIB) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(BUILD)/rust/gc_ssr.o $(ETOBJS) $(ELIB) $(LIB) $(LDLIBS) -o $@

$(ETEST): $(ETOBJS) $(ELIB) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $(ETOBJS) $(ELIB) $(LIB) $(LDLIBS) -o $@

oracle:
	cd oracle && cargo build --release --offline --locked
	cd oracle-engine && cargo build --release --offline --locked
	cd oracle-vrs && cargo build --release --offline --locked

# Les oracles directs doivent aussi retrouver les empreintes publiées avant
# d'appliquer les règles du C (IGS SSR, ordre de l'historique PGM en RINEX 4).
IGS_NORME := python3 -I tools/corpus_igs_norme.py --livraison
$(CORPUS): oracle
	@mkdir -p $(BUILD)
	$(ORACLE) > $@.brut
	python3 -I tools/preuves.py corpus $@.brut
	$(IGS_NORME) corpus < $@.brut > $@.tmp && mv $@.tmp $@

$(ECORPUS): oracle
	@mkdir -p $(BUILD)
	$(EORACLE) > $(ECORPUS_RUST).brut
	python3 -I tools/preuves.py corpus-engine $(ECORPUS_RUST).brut
	$(IGS_NORME) corpus-engine --entete < $(ECORPUS_RUST).brut > $(ECORPUS_RUST).tmp && mv $(ECORPUS_RUST).tmp $(ECORPUS_RUST)
	$(IGS_NORME) corpus-engine < $(ECORPUS_RUST).brut > $@.tmp && mv $@.tmp $@

$(VCORPUS): oracle
	@mkdir -p $(BUILD)
	$(VORACLE) > $@.tmp
	python3 -I tools/preuves.py corpus-vrs $@.tmp
	mv $@.tmp $@

corpus: $(CORPUS) $(ECORPUS) $(VCORPUS)

# Lot 3b : banc des commandes. Jeux simulés (gv-jeux), puis chaque cas de vrs/banc/cas-*.txt
# lancé avec l'exécutable Rust (gnss-vrs-ref) et l'exécutable C ; sorties comparées octet pour
# octet. VBANC_PREFIXE : commande devant l'exécutable C (valgrind).
VJEUXDIR ?= $(BUILD)/jeux
VJEUX   := $(VJEUXDIR)/.fait
VBANC_CAS ?= $(wildcard vrs/banc/cas-*.txt)
$(VJEUX): oracle
	@rm -rf $(VJEUXDIR)
	$(CARGO_TARGET_DIR)/release/gv-jeux $(VJEUXDIR)
	@touch $@
jeux: $(VJEUX)
banc-commandes: $(VBIN) $(VJEUX)
	@cat $(VBANC_CAS) > $(BUILD)/cas-commandes.txt
	vrs/banc/comparer.sh $(CARGO_TARGET_DIR)/release/gnss-vrs-ref $(VBIN) $(VJEUXDIR) $(BUILD)/cas-commandes.txt $(VBANC_PREFIXE)

# Lot 3b : banc réseau du service (contrat du caster), Rust et C sur 127.0.0.1.
banc-reseau: $(VBIN) oracle
	python3 -I vrs/banc/reseau.py $(CARGO_TARGET_DIR)/release/gnss-vrs-ref $(VBIN) $(VBANC_PREFIXE)

.PHONY: banc-reseau-c
banc-reseau-c: $(VBIN)
	python3 -I vrs/banc/reseau_c.py $(VBIN)

# Lot 3b : banc temps réel de la répétition (rejeu, reseau, mobile autour d'un faux caster sur
# 127.0.0.1), Rust puis C, horloge accélérée ; environ 6 minutes.
banc-repetition: $(VBIN) $(VJEUX)
	python3 -I vrs/banc/repetition.py $(CARGO_TARGET_DIR)/release/gnss-vrs-ref $(VBIN) $(VJEUXDIR) $(VBANC_PREFIXE)

test: normes all corpus test-fma
	$(TEST) $(CORPUS)
	$(ETEST) $(ECORPUS)
	$(ETEST)-rust $(ECORPUS_RUST)
	$(VTEST) $(VCORPUS)
	$(MAKE) -s banc-commandes
	$(MAKE) -s banc-reseau
	$(MAKE) -s banc-repetition

.PHONY: test-fma
test-fma: $(BUILD)/eobj/cp_fma_arm.o
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) tests/test_fma.c engine/src/cp_linalg.c $< -Wl,--wrap=fma $(LDFLAGS) $(LDLIBS) -o $(BUILD)/test-fma
	$(BUILD)/test-fma

# Toutes les suites (bibliothèques + essais) compilées sans avertissement avec gcc-14 et clang
# en -std=c23, puis lancées sur les corpus.
NORMES_CC ?= gcc-14 clang
normes: corpus
	@set -e; for cc in $(NORMES_CC); do \
	  echo "== $$cc -std=c23"; \
	  $(MAKE) -s CC=$$cc BUILD=build-normes/$$cc all; \
	  build-normes/$$cc/test_parity -q $(CORPUS); \
	  build-normes/$$cc/test_engine -q $(ECORPUS); \
	  build-normes/$$cc/test_engine-rust -q $(ECORPUS_RUST); \
	  build-normes/$$cc/test_vrs -q $(VCORPUS); \
	  $(MAKE) -s CC=$$cc BUILD=build-normes/$$cc VJEUXDIR=$(VJEUXDIR) banc-commandes; \
	  $(MAKE) -s CC=$$cc BUILD=build-normes/$$cc banc-reseau; \
	done

asan:
	$(MAKE) BUILD=build-asan OPT="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all" \
		LDFLAGS="-fsanitize=address,undefined" all
	$(MAKE) corpus
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		build-asan/test_parity $(CORPUS)
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		build-asan/test_engine $(ECORPUS)
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		build-asan/test_engine-rust $(ECORPUS_RUST)
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		build-asan/test_vrs $(VCORPUS)
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		$(MAKE) -s BUILD=build-asan VJEUXDIR=$(VJEUXDIR) banc-commandes
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:log_path=$(CURDIR)/build-asan/asan-reseau \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(MAKE) -s BUILD=build-asan banc-reseau
	@! ls build-asan/asan-reseau* 2>/dev/null || { cat build-asan/asan-reseau*; exit 1; }

valgrind:
	@command -v valgrind >/dev/null || { echo "valgrind absent"; exit 1; }
	$(MAKE) BUILD=build-vg OPT="-O1 -g" all
	$(MAKE) corpus
	valgrind --error-exitcode=99 --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all \
		build-vg/test_parity $(CORPUS)
	@# Lot 2c : les mondes simulés et les filtres PPP (sim_world, ppp_run, ppp_atmo) coûtent
	@# plusieurs secondes chacun sous valgrind ; on en garde les 12 premiers de chaque sorte (tous
	@# passent sous AddressSanitizer, `make asan`). Les autres fonctions gardent tout le corpus.
	@# Lot 2d : de même pour les réseaux et flux simulés (sn_simulate, bl_run, nr_run, rx_stream).
	awk -F '\t' '($$1 != "sim_world" && $$1 != "ppp_run" && $$1 != "ppp_atmo" && $$1 != "sn_simulate" && \
		$$1 != "bl_run" && $$1 != "nr_run" && $$1 != "rx_stream") || n[$$1]++ < 12' \
		$(ECORPUS) > $(BUILD)/corpus-engine-vg.txt
	valgrind --error-exitcode=99 --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all \
		build-vg/test_engine $(BUILD)/corpus-engine-vg.txt
	@# Lot 3 : scènes de gnss-vrs (réseau simulé, dont une à 1 Hz) et témoins : les 6 premières
	@# de chaque sorte sous valgrind (toutes passent sous AddressSanitizer, `make asan`).
	awk -F '\t' '($$1 != "gv_scene" && $$1 != "gv_temoin" && $$1 != "gv_tuiles") || n[$$1]++ < 6' \
		$(VCORPUS) > $(BUILD)/corpus-vrs-vg.txt
	valgrind --error-exitcode=99 --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all \
		build-vg/test_vrs $(BUILD)/corpus-vrs-vg.txt
	@# Lot 3b : banc des commandes sous valgrind (code 99 au moindre défaut : écart de code).
	$(MAKE) -s BUILD=build-vg VJEUXDIR=$(VJEUXDIR) VBANC_PREFIXE="valgrind -q --error-exitcode=99 --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all --log-file=vg.log" banc-commandes
	@rm -f build-vg/vg-reseau-*.log
	$(MAKE) -s BUILD=build-vg VBANC_PREFIXE="valgrind -q --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all --log-file=$(CURDIR)/build-vg/vg-reseau-%p.log" banc-reseau
	@! grep -l . build-vg/vg-reseau-*.log 2>/dev/null || { cat build-vg/vg-reseau-*.log; exit 1; }

# libFuzzer (clang, ASan + UBSan) : `make fuzz` lance fuzz-moteur, fuzz-vrs et fuzz-rover. Le moteur
# libFuzzer se lie à libstdc++ : on désigne à clang une installation de GCC qui l'a (la plus récente,
# 14, n'est pas toujours complète).
FUZZ_SECONDS ?= 30
# Lecteurs de fichiers du lot 2c, distributeur RTCM, flux des récepteurs, puis les décodeurs de gnss-codec : charge utile RTCM tramée (CRC valide), messages de transformation
# (décodage, réencodage, relecture identique), GGA ; et le contrôle RINEX. Graines versionnées (entrées
# fautives corrigées) : engine/fuzz/graines/<cible>/, rejouées à chaque passage.
FUZZ_CIBLES  := rinex_obs rinex_nav sp3_clk bia antex blq feeder crinex sbf ubx \
                rtcm_charge rtcm_transfo nmea_gga rinex_qc
# Lot 3 (gnss-vrs) : historique CSV du biais du site, trames reçues par le témoin, codes L2 ;
# lot 3b : SINEX du catalogue, requête du caster au service ; répétition : coordonnees.csv, reprise
# (génération, journal), en-tête des réponses du caster, truth.json.
VFUZZ_CIBLES := vrs_historique vrs_temoin_rtcm vrs_l2 vrs_sinex vrs_requete vrs_coordonnees vrs_reprise vrs_entete vrs_truth
FUZZ_GCC_DIR ?= $(patsubst %/,%,$(dir $(lastword $(wildcard /usr/lib/gcc/x86_64-linux-gnu/*/libstdc++.so))))
FUZZ_FLAGS   := -std=$(CSTD) -Wall -Wextra -Wpedantic -Werror -O1 -g -ffp-contract=off -Iinclude \
                -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
                $(if $(FUZZ_GCC_DIR),--gcc-install-dir=$(FUZZ_GCC_DIR))
fuzz: fuzz-moteur fuzz-vrs

fuzz-moteur:
	@mkdir -p build-fuzz
	@set -e; k=0; for c in $(FUZZ_CIBLES); do \
	  clang $(FUZZ_FLAGS) -DFZ_CIBLE=$$k engine/fuzz/fz_readers.c $(ESRCS) $(SRCS) -lm -o build-fuzz/fz_$$c; \
	  mkdir -p build-fuzz/corpus-$$c; \
	  graines=; [ ! -d engine/fuzz/graines/$$c ] || graines=engine/fuzz/graines/$$c; \
	  if ! build-fuzz/fz_$$c -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -rss_limit_mb=2048 -artifact_prefix=build-fuzz/fz_$$c- \
	       -print_final_stats=1 build-fuzz/corpus-$$c $$graines > build-fuzz/fz_$$c.log 2>&1; then \
	    tail -n 40 build-fuzz/fz_$$c.log; exit 1; fi; \
	  echo "fz_$$c : $$(grep -E '^stat::number_of_executed_units' build-fuzz/fz_$$c.log | tr -s ' ') ; aucun plantage en $(FUZZ_SECONDS) s"; \
	  k=$$((k+1)); \
	done

fuzz-vrs:
	@mkdir -p build-fuzz
	@set -e; k=0; for c in $(VFUZZ_CIBLES); do \
	  clang $(FUZZ_FLAGS) -DFZ_CIBLE=$$k vrs/fuzz/fz_vrs.c $(VSRCS) $(ESRCS) $(SRCS) $(VLIBS) -lm -o build-fuzz/fz_$$c; \
	  mkdir -p build-fuzz/corpus-$$c; \
	  if ! build-fuzz/fz_$$c -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -rss_limit_mb=2048 -artifact_prefix=build-fuzz/fz_$$c- \
	       -print_final_stats=1 build-fuzz/corpus-$$c > build-fuzz/fz_$$c.log 2>&1; then \
	    tail -n 40 build-fuzz/fz_$$c.log; exit 1; fi; \
	  echo "fz_$$c : $$(grep -E '^stat::number_of_executed_units' build-fuzz/fz_$$c.log | tr -s ' ') ; aucun plantage en $(FUZZ_SECONDS) s"; \
	  k=$$((k+1)); \
	done

clean:
	rm -rf build build-asan build-vg build-normes build-fuzz

# Version de Rust des références de la Station (oracles et Station Rust des bancs) : celle que
# fixe le rust-toolchain.toml du dépôt Station, lu ici
# pour n'avoir qu'une source. Dans ce dépôt : scripts/separation-station/depot/ ; dans le dépôt
# Station exporté : sa racine. Une partie de la parité dépend de la bibliothèque standard de Rust
# (tables Unicode de st_unicode et st_debug_str, read_to_end/io::copy de smj_mu_rte) : construits
# avec un autre Rust (1.97 par exemple), les oracles donnaient 115 et 1 009 faux écarts.
# Absente de la machine : `rustup toolchain install <version> --profile minimal`.
STATION_RUST_TOML := $(firstword $(wildcard ../rust-toolchain.toml ../scripts/separation-station/depot/rust-toolchain.toml))
# Évaluée seulement quand une cible construit un oracle Rust (affectation différée) : dans l'export du
# hub, qui n'a pas ce fichier, les cibles qui ne compilent que du C (normes, clang récent) ne
# s'arrêtent plus au chargement ; une cible qui a besoin de l'oracle Rust échoue toujours, avec ce message.
STATION_RUST ?= $(or $(strip $(shell sed -n 's/^channel = "\([0-9.]*\)"$$/\1/p' $(STATION_RUST_TOML) 2>/dev/null)),$(error version de Rust de la Station illisible (rust-toolchain.toml introuvable)))

# ---- Partie servie au hub C (c/rtkc-hub), lot 7 ----
# classify::decode_full_json (src/gc_rtcm_full.c, tables tirées de rtcm-rs 0.11.0). JSON écrit par
# c/rtkc-hub/src/json.c (comme serde_json), d'où jansson et les options du hub.
#   make normes-full   chaque fichier compilé par gcc 14 ET clang 18, -std=c23, 0 avertissement
#   make asan-full     outil de comparaison sous ASan + UBSan, et passage court sur l'oracle
#   make tables        régénère src/gc_rtcm_tables.h depuis les sources de rtcm-rs (RTCM_RS_SRC)
#   make tables-check  vérifie que src/gc_rtcm_tables.h suit rtcm-rs
#   make oracle-full   oracle Rust (oracle-full/ : le vrai decode_full_json de gnss-codec)
#   make compare-full  différentiel de decode_full_json contre l'oracle (FULL_N cas par famille,
#                      FULL_GRAINE, RTCM_FICHIERS : enregistrements RTCM publics facultatifs)
PYTHON  ?= python3
HUB     := ../c/rtkc-hub
FULL_WARN = -std=c23 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
          -Wsign-conversion -Wvla -Walloca -Wstrict-prototypes -Wformat=2 -Werror
FULL_CPPFLAGS = -Iinclude -I$(HUB)/src
FULL_SAN = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
RTCM_RS_SRC ?= $(firstword $(wildcard $(HOME)/.cargo/registry/src/*/rtcm-rs-0.11.0/src))
ORACLE_FULL ?= $(CARGO_TARGET_DIR)/release/gnss-codec-full-oracle
FULL_N  ?= 20000
FULL_GRAINE ?= 2026
RTCM_FICHIERS ?=
FULL_SRC = src/gc_geo.c src/gc_rtcm_full.c
FULL_JSON_SRC = $(HUB)/src/json.c $(HUB)/src/buf.c $(HUB)/src/http.c
FULL_ALL_C = $(FULL_SRC) tools/gc_full_cli.c

.PHONY: normes-full asan-full tables tables-check oracle-full compare-full

$(BUILD)/gc-full-cli-san: tools/gc_full_cli.c $(FULL_SRC) src/gc_rtcm_tables.h $(wildcard include/*/*.h)
	@mkdir -p $(BUILD)
	$(CC) $(FULL_CPPFLAGS) $(FULL_WARN) $(FULL_SAN) tools/gc_full_cli.c src/gc_rtcm_full.c $(FULL_JSON_SRC) -ljansson -lm -o $@

normes-full:
	@set -e; for cc in gcc-14 clang-18; do \
	  for f in $(FULL_ALL_C); do \
	    $$cc $(FULL_CPPFLAGS) $(FULL_WARN) -O2 -c $$f -o /dev/null || { echo "ÉCHEC : $$cc $$f"; exit 1; }; \
	  done; \
	  echo "normes-full : $$cc -std=c23 : $(words $(FULL_ALL_C)) fichiers, 0 avertissement"; \
	done

asan-full: $(BUILD)/gc-full-cli-san tables-check
	@printf 'full d300133ed00008e8f2e4d65b1c3f8cdd7db2c1e7c3a0d6f0b5\nfull d3\nfull 00\n' | \
	  ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 $(BUILD)/gc-full-cli-san >/dev/null
	@if [ -x "$(ORACLE_FULL)" ]; then \
	  ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 $(PYTHON) -I tools/compare_full.py --oracle $(ORACLE_FULL) \
	    --c $(BUILD)/gc-full-cli-san --n 4000 --graine $(FULL_GRAINE); \
	else echo "asan-full : oracle absent ($(ORACLE_FULL)), essai court seulement"; fi

tables:
	$(PYTHON) -I tools/rtcm_rs_tables.py $(RTCM_RS_SRC) > src/gc_rtcm_tables.h

tables-check:
	@test -n "$(RTCM_RS_SRC)" || { echo "sources de rtcm-rs 0.11.0 absentes (cargo fetch)"; exit 1; }
	@$(PYTHON) -I tools/rtcm_rs_tables.py $(RTCM_RS_SRC) | diff -q - src/gc_rtcm_tables.h >/dev/null \
	  || { echo "src/gc_rtcm_tables.h ne suit plus rtcm-rs : make tables"; exit 1; }
	@echo "tables-check : tables identiques à rtcm-rs ($(RTCM_RS_SRC))"

oracle-full:
	cd oracle-full && cargo build --offline --locked --release

compare-full: $(BUILD)/gc-full-cli-san
	$(PYTHON) -I tools/compare_full.py --oracle $(ORACLE_FULL) --c $(BUILD)/gc-full-cli-san \
	  --n $(FULL_N) --graine $(FULL_GRAINE) $(if $(RTCM_FICHIERS),--fichiers $(RTCM_FICHIERS))

# Lot D (espace-rover : releve, rover-core, exécutable rtkc-rover) : cibles rover,
# test-rover, banc-rover, normes-rover, asan-rover, valgrind-rover, fuzz-rover.
include rover/rover.mk

# Les trois témoins sont contrôlés au complet. Seule la préparation lance Rust. Les relevés figés suivent les
# conventions SSR du Rust : les programmes comparés sont construits dans une copie qui les reprend.
GEL_ENTREES ?= $(BUILD)/gel
SSR_RUST_PATCH ?= $(CURDIR)/../c/rtkc-hub/tests/conventions-ssr-rust.patch
CONV      = $(BUILD)/conventions
CONV_MAKE = $(MAKE) -C $(CONV)/c_port CC="$(CC)" BUILD=build
.PHONY: preparer-preuves preuves-moteur preuves-codec falsifier-preuves preuves-conventions
# Sorties brutes du Rust : le corpus de make corpus est mis à la norme IGS SSR, pas les relevés figés.
preparer-preuves: oracle
	@mkdir -p $(BUILD)/gel-rust
	$(ORACLE) > $(BUILD)/gel-rust/corpus.txt
	$(EORACLE) > $(BUILD)/gel-rust/corpus-engine.txt
	$(VORACLE) > $(BUILD)/gel-rust/corpus-vrs.txt
	python3 -I tools/preuves.py preparer "$(BUILD)/gel-rust" "$(GEL_ENTREES)"

preuves-conventions:
	bash tools/preuves_conventions.sh "$(CONV)" "$(SSR_RUST_PATCH)"

# Le premier passage doit retrouver les sommes publiées avant de fournir la moindre
# réponse au deuxième. test_engine-rust est un exécutable C (conventions SSR historiques).
.PHONY: controles-c
preuves-moteur: preuves-conventions $(TEST) $(ETEST) $(ETEST)-rust $(VTEST)
	+$(CONV_MAKE) build/test_parity build/test_engine build/test_vrs
	python3 -I tools/preuves.py verifier "$(CONV)/c_port/build" "$(GEL_ENTREES)" --livraison "$(BUILD)"

controles-c: $(TEST) $(ETEST) $(VTEST)
	python3 -I tools/essai_contrats_c.py
	$(TEST) --c-seul
	$(ETEST) --c-seul
	$(VTEST) --c-seul

preuves-codec: preuves-conventions
	+$(CONV_MAKE) build/test_parity
	python3 -I tools/preuves.py codec "$(CONV)/c_port/build" "$(GEL_ENTREES)"

falsifier-preuves: preuves-moteur
	+bash tools/gel_falsification.sh "$(GEL_ENTREES)" "$(SSR_RUST_PATCH)"
