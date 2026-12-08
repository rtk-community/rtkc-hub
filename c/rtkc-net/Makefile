# Cœur réseau en C (C23). Compilation native, au plus 4 travaux.
# Aucune dépendance hors libc et libm pour le calcul GNSS : le temps, la
# lecture du RINEX de navigation viennent de c_port (../../c_port,
# libgnss_codec.a et libgnss_engine.a, C23), construit ici. Ni MRTKLIB, ni
# LAPACK, ni BLAS. pthread (dans la libc) pour la frontière gnss_net.h.
#
#   make              mnet-etat, mnet-vidage, test-suite, mnet-gnss-net, test-gnss-net (gcc-14)
#   make CC=clang     idem avec clang 18
#   make normes       gcc-14 puis clang, -std=c23 -Wpedantic -Werror, 0 avertissement
#   make asan         ASan + UBSan (gcc-14) : test-suite, puis mnet-etat et
#                     mnet-vidage sur chaque dossier de JEUX
#   make valgrind     test-suite et mnet-etat sous valgrind sur le premier jeu
#   make fuzz         libFuzzer (clang) : fuzz_obs, fuzz_nav et fuzz_gnet, FUZZ_SECONDS chacun
#   make check        en-tête public identique à celui du crate, test-suite, asan
#   make oracle       l'oracle Rust séparé (oracle/, cargo hors ligne, CARGO_TARGET_DIR)
#   make parite TRAVAIL=…   état complet au bit près contre l'oracle, sur les réseaux simulés
#                     de TRAVAIL (preuves/ancien-nouveau.sh les crée)
#   make parite-gnss-net GNSS_NET_RS=… GNSS_SIM=…   mnet-gnss-net contre gnss-net (Rust)

JOBS ?= 4
CC ?= gcc-14
ifeq ($(origin CC),default)
CC := gcc-14
endif

CPORT := ../../c_port
# Dossier de construction de c_port propre à ce cœur et au compilateur.
CPORT_BUILD ?= $(CURDIR)/build/c_port-$(notdir $(CC))
CPORT_LIBS := $(CPORT_BUILD)/libgnss_engine.a $(CPORT_BUILD)/libgnss_codec.a
# gc_rtcm_full.c (jansson) ne sert qu'au hub C : c_port l'écarte de ses bibliothèques, et le
# fuzzing, qui compile les sources de c_port avec le harnais, l'écarte aussi.
CPORT_SRCS := $(filter-out $(CPORT)/src/gc_rtcm_full.c,$(wildcard $(CPORT)/src/*.c $(CPORT)/engine/src/*.c))

OPT ?= -O2
WARN := -std=c23 -Wall -Wextra -Wpedantic -Werror
# -ffp-contract=off : pas de fusion multiplication-addition implicite (bits
# identiques entre compilateurs, comme c_port).
CFLAGS := $(WARN) $(OPT) -ffp-contract=off -Iinclude -Isrc -I$(CPORT)/include $(EXTRA_CFLAGS)
LDLIBS := $(CPORT_LIBS) -lm -pthread

# Dossiers de gnss-sim network (triangles simulés) pour asan, valgrind et check.
BANC ?= /tmp/mnet-b
JEUX ?= $(BANC)
BASES ?= B001,B002,B003
virgule := ,
MAITRE := $(firstword $(subst $(virgule), ,$(BASES)))
FUZZ_SECONDS ?= 60
BIN ?= .

LIBSRC := src/reseau.c
SRC := src/mnet-etat.c $(LIBSRC) src/gnss_net.c
HDR := $(wildcard src/*.h include/*.h)

.PHONY: all bins clean cport normes asan valgrind fuzz check oracle parite parite-gnss-net aarch64

all: bins

bins: $(BIN)/mnet-etat $(BIN)/mnet-vidage $(BIN)/test-suite $(BIN)/mnet-gnss-net $(BIN)/test-gnss-net

cport: $(CPORT_LIBS)

$(CPORT_LIBS) &: $(CPORT_SRCS) $(wildcard $(CPORT)/include/*/*.h $(CPORT)/engine/src/*.h)
	$(MAKE) -C $(CPORT) CC=$(CC) OPT="$(OPT)" EXTRA_CFLAGS="$(EXTRA_CFLAGS)" BUILD=$(CPORT_BUILD) $(CPORT_LIBS)

$(BIN)/mnet-etat: $(SRC) $(HDR) $(CPORT_LIBS)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

$(BIN)/mnet-vidage: src/mnet-vidage.c $(LIBSRC) src/gnss_net.c $(HDR) $(CPORT_LIBS)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ src/mnet-vidage.c $(LIBSRC) src/gnss_net.c $(LDLIBS)

# gnss-net du hub (crates/hub/src/bin/gnss_net.rs) : en-têtes internes de c_port (texte, JSON).
GNET_CFLAGS := -I$(CPORT)/engine/src
$(BIN)/mnet-gnss-net: src/mnet-gnss-net.c src/gnet_serde.c src/gnet.h $(CPORT_LIBS)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) $(GNET_CFLAGS) -o $@ src/mnet-gnss-net.c src/gnet_serde.c $(LDLIBS)
# Essais : ceux de gnss_net.rs (options, triangle simulé sur fichiers) et les messages de serde_json.
$(BIN)/test-gnss-net: src/test-gnss-net.c src/mnet-gnss-net.c src/gnet_serde.c src/gnet.h $(CPORT_LIBS)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) $(GNET_CFLAGS) -DGNET_NO_MAIN -o $@ src/test-gnss-net.c src/mnet-gnss-net.c src/gnet_serde.c $(LDLIBS)

$(BIN)/test-suite: src/test-suite.c $(LIBSRC) $(HDR) $(CPORT_LIBS)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -o $@ src/test-suite.c $(LIBSRC) $(LDLIBS)

# Les deux compilateurs, toutes les sources du cœur (harnais compris), c_port
# reconstruit avec chacun. Tout avertissement est une erreur.
normes:
	@mkdir -p build
	@for cc in gcc-14 clang; do \
	  echo "== $$cc -std=c23 -Wall -Wextra -Wpedantic -Werror"; \
	  $(MAKE) --no-print-directory CC=$$cc BIN=build/normes-$$cc bins >build/normes-$$cc.log 2>&1 || \
	    { $(MAKE) --no-print-directory CC=$$cc BIN=build/normes-$$cc bins; exit 1; }; \
	  for f in src/fuzz_obs.c src/fuzz_nav.c src/fuzz_gnet.c; do \
	    $$cc $(WARN) -O2 -ffp-contract=off -Iinclude -Isrc -I$(CPORT)/include $(GNET_CFLAGS) -c $$f -o /dev/null || exit 1; \
	  done; \
	  n=$$(grep -c 'warning:' build/normes-$$cc.log || true); \
	  echo "   $$cc : $$($$cc --version | head -1) ; avertissements : $$n"; \
	done

ASAN_FLAGS := -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all

asan:
	$(MAKE) --no-print-directory CC=gcc-14 OPT="$(ASAN_FLAGS)" CPORT_BUILD=$(CURDIR)/build/c_port-asan \
		BIN=build/asan bins
	cd . && ASAN_OPTIONS=detect_leaks=1 build/asan/test-suite tests/suite-obs.obs
	TMPDIR=$(CURDIR)/build/asan ASAN_OPTIONS=detect_leaks=1 build/asan/test-gnss-net 2>/dev/null
	@for d in $(JEUX); do \
	  if [ ! -f $$d/brdc.nav ]; then echo "asan : $$d absent (gnss-sim network), sauté"; continue; fi; \
	  ASAN_OPTIONS=detect_leaks=1 build/asan/mnet-etat --simule $$d --etat build/asan/etat.csv \
	    --maitre $(MAITRE) --bases $(BASES) --debut-h 10 --heures 24 || exit 1; \
	  ASAN_OPTIONS=detect_leaks=1 build/asan/mnet-vidage $$d $(BASES) >build/asan/vidage.txt || exit 1; \
	  echo "asan : $$d, $$(wc -l <build/asan/etat.csv) lignes, $$(grep -c '^epoque' build/asan/vidage.txt) époques gnss_net, aucun diagnostic"; \
	  for v in "" "--truth tests/verite-mini.json" "--truth tests/coordonnees.csv" "--l2 declare --systems E"; do \
	    ASAN_OPTIONS=detect_leaks=1 build/asan/mnet-gnss-net --dir $$d $$v --json build/asan/gnet.json \
	      --corrections build/asan/gnet.csv 2>build/asan/gnet.txt; \
	    c=$$?; [ $$c -le 2 ] || { cat build/asan/gnet.txt; exit 1; }; \
	    echo "asan : mnet-gnss-net --dir $$d $$v : code $$c, aucun diagnostic"; \
	  done; \
	done

valgrind: bins
	valgrind --error-exitcode=99 --leak-check=full -q $(BIN)/test-suite tests/suite-obs.obs
	@TMPDIR=$(CURDIR)/build valgrind --error-exitcode=99 --leak-check=full --errors-for-leak-kinds=all -q \
	  $(BIN)/test-gnss-net >build/gnet-vg-essais.txt 2>&1 || { cat build/gnet-vg-essais.txt; exit 1; }
	@echo "valgrind : test-gnss-net, $$(tail -1 build/gnet-vg-essais.txt), aucune erreur, aucune fuite"
	@d=$(firstword $(JEUX)); \
	if [ -f $$d/brdc.nav ]; then \
	  valgrind --error-exitcode=99 --leak-check=full --errors-for-leak-kinds=all -q $(BIN)/mnet-etat \
	    --simule $$d --etat /dev/null --maitre $(MAITRE) --bases $(BASES) --debut-h 10 --heures 1 && \
	  valgrind --error-exitcode=99 --leak-check=full --errors-for-leak-kinds=all -q $(BIN)/mnet-vidage \
	    $$d $(BASES) >/dev/null && \
	  for v in "" "--truth tests/verite-mini.json" "--truth tests/coordonnees.csv"; do \
	    valgrind --error-exitcode=99 --leak-check=full --errors-for-leak-kinds=all -q $(BIN)/mnet-gnss-net \
	      --dir $$d $$v --corrections /dev/null >/dev/null 2>build/gnet-vg.txt; \
	    c=$$?; [ $$c -le 2 ] || { cat build/gnet-vg.txt; exit 1; }; \
	  done && echo "valgrind : $$d, aucune erreur, aucune fuite (mnet-gnss-net compris)"; \
	else echo "valgrind : $$d absent, sauté"; fi

# libFuzzer : clang 18, c_port compilé avec le harnais.
FUZZ_FLAGS := -std=c23 -O1 -g -ffp-contract=off -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	-Iinclude -Isrc -I$(CPORT)/include

fuzz:
	@mkdir -p build/fuzz/corpus-obs build/fuzz/corpus-nav build/fuzz/corpus-gnet
	cp tests/*.obs build/fuzz/corpus-obs/
	cp tests/court.nav build/fuzz/corpus-nav/
	{ printf '\000'; cat tests/verite-mini.json; } >build/fuzz/corpus-gnet/verite
	{ printf '\001'; cat tests/coordonnees.csv; } >build/fuzz/corpus-gnet/coords
	printf '\002G,E' >build/fuzz/corpus-gnet/systems
	printf '\003TLSE00FRA' >build/fuzz/corpus-gnet/code4
	clang $(FUZZ_FLAGS) -o build/fuzz/fuzz_obs src/fuzz_obs.c $(LIBSRC) $(CPORT_SRCS) -lm
	clang $(FUZZ_FLAGS) -o build/fuzz/fuzz_nav src/fuzz_nav.c $(CPORT_SRCS) -lm
	clang $(FUZZ_FLAGS) $(GNET_CFLAGS) -DGNET_NO_MAIN -o build/fuzz/fuzz_gnet src/fuzz_gnet.c src/mnet-gnss-net.c \
	  src/gnet_serde.c $(CPORT_SRCS) -lm
	@for c in obs nav gnet; do \
	  (cd build/fuzz && ./fuzz_$$c corpus-$$c -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=60 \
	    -rss_limit_mb=2048 -print_final_stats=1 >fuzz_$$c.log 2>&1) || { tail -40 build/fuzz/fuzz_$$c.log; exit 1; }; \
	  echo "fuzz_$$c : $$(grep -E '^stat::number_of_executed_units' build/fuzz/fuzz_$$c.log | tr -s ' ') ; aucun plantage en $(FUZZ_SECONDS) s"; \
	done

# L'en-tête public est celui de crates/gnss-net-ffi/include/gnss_net.h (ancien dépôt,
# branche travail/moteur-reseau-c) : comparé octet pour octet le 26/11/2026, identique.
# Ce crate n'est pas dans ce dépôt ; s'il y entre, l'en-tête doit lui rester identique.
ENTETE_REF := ../../crates/gnss-net-ffi/include/gnss_net.h

check: bins
	@if [ -f $(ENTETE_REF) ]; then \
		cmp -s include/gnss_net.h $(ENTETE_REF) || { echo "gnss_net.h différent de $(ENTETE_REF)"; exit 1; }; \
	else \
		echo "check : $(ENTETE_REF) absent de ce dépôt, comparaison de l'en-tête sautée"; \
	fi
	$(BIN)/test-suite tests/suite-obs.obs
	TMPDIR=$(CURDIR)/build $(BIN)/test-gnss-net 2>/dev/null
	$(MAKE) --no-print-directory asan JEUX="$(JEUX)"

# Oracle Rust séparé : projet Cargo à part (espace de travail vide, Cargo.lock propre),
# dépend de ../../../crates/gnss-engine. Hors ligne.
CARGO_TARGET_DIR ?= $(CURDIR)/oracle/target
export CARGO_TARGET_DIR
ORACLE := $(CARGO_TARGET_DIR)/release/mnet-oracle
TRAVAIL ?= /tmp/mnet-jeux

oracle:
	cd oracle && cargo build --release --offline --locked

parite: bins oracle
	preuves/oracle.sh $(CURDIR)/$(BIN)/mnet-etat $(ORACLE) $(TRAVAIL)

# gnss-net : comparaison avec le programme Rust sur des réseaux de gnss-sim network (codes de
# sortie, JSON, CSV, résumé ; seuls le coût et la mémoire lue dans /proc sont masqués). Les deux
# binaires Rust se construisent à part :
#   cargo build --release -p rtkc-hub --bin gnss-net --bin gnss-sim
GNSS_NET_RS ?=
GNSS_SIM ?=
parite-gnss-net: $(BIN)/mnet-gnss-net
	@[ -x "$(GNSS_NET_RS)" ] && [ -x "$(GNSS_SIM)" ] || { \
		echo "parite-gnss-net : GNSS_NET_RS=<gnss-net Rust> GNSS_SIM=<gnss-sim Rust> attendus"; exit 1; }
	python3 -I preuves/gnss-net.py --rust $(GNSS_NET_RS) --sim $(GNSS_SIM) --c $(BIN)/mnet-gnss-net

# Compilation croisée : c_port et le cœur, en C23, sans autre bibliothèque.
# Pas de mesure de vitesse sous émulation. Voir README, protocole Pi 5.
aarch64:
	@command -v aarch64-linux-gnu-gcc >/dev/null || { \
		echo "absent : sudo apt-get install gcc-aarch64-linux-gnu"; exit 1; }
	$(MAKE) CC=aarch64-linux-gnu-gcc BIN=build/aarch64 bins

clean:
	rm -rf mnet-etat mnet-etat-asan mnet-vidage test-suite mnet-gnss-net test-gnss-net build
