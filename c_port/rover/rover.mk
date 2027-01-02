# Lot D : port C23 d'espace-rover (releve avec ses couches, rover-core, l'exécutable
# rtkc-rover). Inclus par le Makefile de c_port ; dossier de compilation propre (RVBUILD,
# build-rover par défaut).
#   make rover            librover.a, test_rover et rtkc-rover (gcc-14 ; CC=clang pour clang 18)
#   make test-rover       oracle Rust (oracle-rover) -> corpus -> comparaison, puis le banc
#   make banc-rover       banc Rust/C sur 127.0.0.1 (rover/banc/banc.py)
#   make normes-rover     gcc-14 et clang 18 en -std=c23 -Werror, puis le corpus et le banc
#   make asan-rover       ASan + UBSan (fuites comprises) : corpus et banc
#   make valgrind-rover   valgrind (corpus échantillonné, puis le banc)
#   make fuzz-rover       libFuzzer (clang) : 12 cibles, FUZZ_SECONDS chacune
# Les cibles générales test, normes, asan, valgrind et fuzz les appellent aussi.
#
# Calcul GNSS : libc et libm. Réseau : libevent 2.1 (et son pont OpenSSL pour NTRIP et le hub en
# TLS). Couches de releve (GeoPackage) : SQLite 3.54.1, l'amalgamation de libsqlite3-sys 0.39.1
# (tiers/sqlite, REGLES.md § 2 bis), compilée comme code tiers : en-tête en -isystem, sans
# nos avertissements ni -Werror, avec les -D du build.rs de libsqlite3-sys en mode « bundled ».

RVBUILD ?= build-rover
RSRCS   := $(wildcard rover/src/*.c)
ROBJS   := $(patsubst rover/src/%.c,$(BUILD)/robj/%.o,$(RSRCS)) $(BUILD)/robj/rl_grilles.o \
           $(BUILD)/robj/sqlite3.o
RTSRCS  := $(wildcard rover/tests/*.c)
RTESTS  := $(patsubst rover/tests/%.c,$(BUILD)/rtobj/%.o,$(RTSRCS))
RTOBJS  := $(RTESTS) $(BUILD)/tobj/harness.o
RLIB    := $(BUILD)/librover.a
RTEST   := $(BUILD)/test_rover
RBIN    := $(BUILD)/rtkc-rover
RHDRS   := $(EHDRS) $(wildcard include/rover/*.h rover/src/*.h)
RLIBS   := -levent_openssl -levent_extra -levent_core -lssl -lcrypto -lpthread -ldl
# Pas dans le dépôt : téléchargé et vérifié au premier besoin (tiers/bibliotheques.sh).
SQLITE_DIR  := ../tiers/sources/sqlite
SQLITE_DEFS := -DSQLITE_CORE -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_ENABLE_API_ARMOR \
               -DSQLITE_ENABLE_COLUMN_METADATA -DSQLITE_ENABLE_DBSTAT_VTAB -DSQLITE_ENABLE_FTS3 \
               -DSQLITE_ENABLE_FTS3_PARENTHESIS -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_JSON1 \
               -DSQLITE_ENABLE_LOAD_EXTENSION=1 -DSQLITE_ENABLE_RTREE -DSQLITE_ENABLE_STAT4 \
               -DSQLITE_SOUNDEX -DSQLITE_THREADSAFE=1 -DSQLITE_USE_URI -DHAVE_USLEEP=1 -DHAVE_ISNAN \
               -D_POSIX_THREAD_SAFE_FUNCTIONS -DHAVE_LOCALTIME_R
# Oracle : projet Cargo à part (oracle-rover), Cargo.lock copié de celui d'espace-rover.
RVCARGO   ?= $(CARGO_TARGET_DIR)
RORACLE   := $(RVCARGO)/release/rover-oracle
RREF      := $(RVCARGO)/release/rtkc-rover-ref
RCORPUS   := $(RVBUILD)/corpus-rover.txt
RVRUN     := ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

.PHONY: sqlite-pret
sqlite-pret:
	@TIERS_SOURCES= ../tiers/bibliotheques.sh sqlite
$(SQLITE_DIR)/sqlite3.c $(SQLITE_DIR)/sqlite3.h: | sqlite-pret ;
# Le pilote commun tests/harness.c n'inclut pas sqlite3.h. Seuls les objets du rover l'attendent.
$(patsubst rover/src/%.c,$(BUILD)/robj/%.o,$(RSRCS)) $(RTESTS) $(BUILD)/robj/sqlite3.o: | sqlite-pret

.PHONY: rover clean-rover oracle-rover corpus-rover test-rover banc-rover normes-rover asan-rover \
        valgrind-rover fuzz-rover

rover: $(RLIB) $(RTEST) $(RBIN)

# Grilles RAF20 et RAC23 de releve (`include_bytes!`) : tableaux C engendrés (pas de #embed).
$(BUILD)/bin2c: rover/outils/bin2c.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $< -o $@

$(BUILD)/rgen/rl_grilles.c: $(BUILD)/bin2c ../espace-rover/releve/data/raf20.bin ../espace-rover/releve/data/rac23.bin
	@mkdir -p $(dir $@)
	$(BUILD)/bin2c RL_RAF20 ../espace-rover/releve/data/raf20.bin > $@.tmp
	$(BUILD)/bin2c RL_RAC23 ../espace-rover/releve/data/rac23.bin | tail -n +3 >> $@.tmp
	mv $@.tmp $@

$(BUILD)/robj/rl_grilles.o: $(BUILD)/rgen/rl_grilles.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/robj/%.o: rover/src/%.c $(RHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -isystem $(SQLITE_DIR) -c $< -o $@

$(BUILD)/rtobj/%.o: rover/tests/%.c $(RHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -isystem $(SQLITE_DIR) -c $< -o $@

$(BUILD)/rbobj/%.o: rover/bin/%.c $(RHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Code tiers : ni WARN (-std, -W…, -Werror) ni -ffp-contract ; seulement OPT (sanitiseurs compris).
$(BUILD)/robj/sqlite3.o: $(SQLITE_DIR)/sqlite3.c $(SQLITE_DIR)/sqlite3.h
	@mkdir -p $(dir $@)
	$(CC) $(OPT) -w $(SQLITE_DEFS) -c $< -o $@

$(RLIB): $(ROBJS)
	@rm -f $@
	ar rcs $@ $^

$(RTEST): $(RTOBJS) $(RLIB) $(ELIB) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $(RTOBJS) $(RLIB) $(ELIB) $(LIB) $(RLIBS) $(LDLIBS) -o $@

$(RBIN): $(BUILD)/rbobj/rtkc_rover.o $(RLIB) $(ELIB) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(RLIB) $(ELIB) $(LIB) $(RLIBS) $(LDLIBS) -o $@

# L'oracle écrit le corpus (format `nom<TAB>entrée<TAB>sortie`) et construit aussi
# rtkc-rover-ref, l'exécutable Rust tiré de espace-rover/rover/src/main.rs, pour le banc.
oracle-rover:
	cd oracle-rover && CARGO_TARGET_DIR=$(RVCARGO) cargo build --release --offline --locked

$(RCORPUS): oracle-rover
	@mkdir -p $(RVBUILD)
	$(RORACLE) > $(RCORPUS).tmp && mv $(RCORPUS).tmp $(RCORPUS)

corpus-rover: $(RCORPUS)

# Banc (rover/banc/banc.py) : --check et arguments, puis scénarios en marche face aux mêmes faux
# serveurs sur 127.0.0.1 (récepteur TCP et série, casters, hub, clients NMEA, gpsd, UDP, NTRIP
# local, API et WebSocket, MAVLink). Environ 4 minutes. BANC_SEULS=check,principal,… restreint
# les parties ; VBANC_PREFIXE précède l'exécutable C (valgrind). RBANC_C : l'exécutable C essayé.
RBANC_C ?= $(RVBUILD)/rtkc-rover
banc-rover: oracle-rover
	$(if $(filter $(RVBUILD)/rtkc-rover,$(RBANC_C)),$(MAKE) -s BUILD=$(RVBUILD) $(RVBUILD)/rtkc-rover)
	python3 -I rover/banc/banc.py $(RREF) $(RBANC_C) $(VBANC_PREFIXE)

test-rover: corpus-rover
	$(MAKE) -s BUILD=$(RVBUILD) rover
	$(RVBUILD)/test_rover $(RCORPUS)
	$(MAKE) -s banc-rover

NORMES_CC ?= gcc-14 clang
normes-rover: corpus-rover
	@set -e; for cc in $(NORMES_CC); do \
	  echo "== rover : $$cc -std=c23"; \
	  $(MAKE) -s CC=$$cc BUILD=$(RVBUILD)/normes-$$cc rover; \
	  $(RVBUILD)/normes-$$cc/test_rover -q $(RCORPUS); \
	  $(MAKE) -s CC=$$cc RBANC_C=$(RVBUILD)/normes-$$cc/rtkc-rover banc-rover; \
	done

asan-rover: corpus-rover
	$(MAKE) -s BUILD=$(RVBUILD)/asan OPT="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all" \
		LDFLAGS="-fsanitize=address,undefined" rover
	$(RVRUN) $(RVBUILD)/asan/test_rover $(RCORPUS)
	@rm -f $(RVBUILD)/asan/asan-rover*
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:log_path=$(CURDIR)/$(RVBUILD)/asan/asan-rover \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1:log_path=$(CURDIR)/$(RVBUILD)/asan/asan-rover \
		$(MAKE) -s RBANC_C=$(RVBUILD)/asan/rtkc-rover banc-rover
	@! ls $(RVBUILD)/asan/asan-rover* 2>/dev/null || { cat $(RVBUILD)/asan/asan-rover*; exit 1; }

# valgrind : les RVG_N premiers cas de chaque fonction (tous passent sous AddressSanitizer,
# `make asan-rover`), puis le banc avec valgrind devant l'exécutable C.
RVG_N ?= 400
RVG    = valgrind -q --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all
valgrind-rover: corpus-rover
	@command -v valgrind >/dev/null || { echo "valgrind absent"; exit 1; }
	$(MAKE) -s BUILD=$(RVBUILD)/vg OPT="-O1 -g" rover
	awk -F '\t' 'n[$$1]++ < $(RVG_N)' $(RCORPUS) > $(RVBUILD)/corpus-rover-vg.txt
	$(RVG) --error-exitcode=99 $(RVBUILD)/vg/test_rover $(RVBUILD)/corpus-rover-vg.txt
	@rm -f $(RVBUILD)/vg/vg-rover-*.log
	$(MAKE) -s RBANC_C=$(RVBUILD)/vg/rtkc-rover \
		VBANC_PREFIXE="$(RVG) --log-file=$(CURDIR)/$(RVBUILD)/vg/vg-rover-%p.log" banc-rover
	@! grep -l . $(RVBUILD)/vg/vg-rover-*.log 2>/dev/null || { cat $(RVBUILD)/vg/vg-rover-*.log; exit 1; }

# libFuzzer (clang, ASan + UBSan). Texte JSON, requêtes de l'application (releve), ANTEX ; puis
# les entrées du cœur (NMEA, démultiplexeur, MAVLink, configuration, adresses, gpsd).
# rv_reseau : le rover entier sur 127.0.0.1 (API et WebSocket, réponse du caster aux corrections
# et à la source, NTRIP local, gpsd, flux du récepteur, hub), voir rover/fuzz/fz_rover_reseau.c.
# Couches (GeoPackage) : rl_couches joue une requête par ligne sur un projet neuf ; rl_gpkg relit
# un fichier p.gpkg quelconque (et son -wal), graines tirées des projets écrits par rl_couches et
# de leurs copies piégées (graines_gpkg_piegees.py : noms ../, guillemet, point-virgule…,
# géométries tronquées) ; il vérifie qu'aucune photo ne s'écrit hors du dossier du projet.
# SQLite y est un objet à part, compilé sans nos avertissements (code tiers). Graines et corpus
# sous $(RVBUILD)/fuzz (jamais versionnés).
RFUZZ_CIBLES := rv_json rl_call rl_antex rv_nmea rv_demux rv_mavlink rv_config rv_addr rv_gpsd rv_reseau \
                rl_couches rl_gpkg
RVFZ := $(RVBUILD)/fuzz
$(RVFZ)/sqlite3.o: $(SQLITE_DIR)/sqlite3.c | sqlite-pret
	@mkdir -p $(dir $@)
	clang -O1 -g -fsanitize=address,undefined -w $(SQLITE_DEFS) -c $< -o $@
fuzz-rover: $(RVFZ)/sqlite3.o
	$(MAKE) -s BUILD=$(RVBUILD) $(RVBUILD)/rgen/rl_grilles.c
	@set -e; k=0; for c in $(RFUZZ_CIBLES); do \
	  dict=; graines=; maxlen=8192; \
	  case $$c in \
	  rv_reseau) src="rover/fuzz/fz_rover_reseau.c $(filter-out rover/src/rv_start.c,$(RSRCS))"; dict=-dict=rover/fuzz/reseau.dict; \
	    python3 -I rover/fuzz/graines_reseau.py $(RVFZ)/graines-$$c; graines=$(RVFZ)/graines-$$c ;; \
	  rl_couches) src="-DFZ_CIBLE=0 rover/fuzz/fz_rover_couches.c $(RSRCS)"; dict=-dict=rover/fuzz/couches.dict; \
	    python3 -I rover/fuzz/graines_couches.py $(RVFZ)/graines-$$c; graines=$(RVFZ)/graines-$$c ;; \
	  rl_gpkg) src="-DFZ_CIBLE=1 rover/fuzz/fz_rover_couches.c $(RSRCS)"; maxlen=262144; \
	    rm -rf $(RVFZ)/graines-$$c; mkdir -p $(RVFZ)/graines-$$c; \
	    FZ_GRAINES_GPKG=$(RVFZ)/graines-$$c $(RVFZ)/fz_rl_couches -runs=0 $(RVFZ)/graines-rl_couches > /dev/null 2>&1; \
	    python3 -I rover/fuzz/graines_gpkg_piegees.py $(RVFZ)/graines-$$c; \
	    graines=$(RVFZ)/graines-$$c ;; \
	  *) src="-DFZ_CIBLE=$$k rover/fuzz/fz_rover.c $(RSRCS)" ;; \
	  esac; \
	  clang $(FUZZ_FLAGS) -isystem $(SQLITE_DIR) $$src $(RVBUILD)/rgen/rl_grilles.c $(ESRCS) $(SRCS) $(RVFZ)/sqlite3.o $(RLIBS) -lm -o $(RVFZ)/fz_$$c; \
	  mkdir -p $(RVFZ)/corpus-$$c; \
	  if ! $(RVFZ)/fz_$$c -max_total_time=$(FUZZ_SECONDS) -max_len=$$maxlen -rss_limit_mb=2048 $$dict -artifact_prefix=$(RVFZ)/fz_$$c- \
	       -print_final_stats=1 $(RVFZ)/corpus-$$c $$graines > $(RVFZ)/fz_$$c.log 2>&1; then \
	    tail -n 40 $(RVFZ)/fz_$$c.log; exit 1; fi; \
	  echo "fz_$$c : $$(grep -E '^stat::number_of_executed_units' $(RVFZ)/fz_$$c.log | tr -s ' ') ; aucun plantage en $(FUZZ_SECONDS) s"; \
	  k=$$((k+1)); \
	done

# Branchement sur les cibles générales (prérequis seulement : les recettes restent celles du
# Makefile).
normes: normes-rover
asan: asan-rover
valgrind: valgrind-rover
fuzz: fuzz-rover
test: test-rover

clean-rover:
	rm -rf $(RVBUILD)
clean: clean-rover

# ---- Pont Android (espace-rover/rover-android) -----------------------------------------------
# librover_android.so : rv_android.c (Bridge) et rv_android_jni.c (fonctions Java_…), sur
# librover compilée en -fPIC (BUILD=$(RVBUILD)/pic par android-rover). En-têtes JNI du JDK
# (JAVA_HOME) ; aucun NDK : la bibliothèque est essayée sur l'ordinateur, avec une vraie JVM.
#   make android-rover      la bibliothèque et test_android (essais de lib.rs repris)
#   make compare-android    comparaison JNI avec la bibliothèque Rust (RUST_ANDROID_SO=…, construite par
#                           `cargo build --offline --locked -p rover-android` dans espace-rover)
#   make asan-android, valgrind-android, fuzz-android
JAVA_HOME ?= /usr/lib/jvm/java-21-openjdk-amd64
JNI_INC   := -isystem $(JAVA_HOME)/include -isystem $(JAVA_HOME)/include/linux
RASRCS    := rover/android/rv_android.c rover/android/rv_android_jni.c
RAOBJS    := $(patsubst rover/android/%.c,$(BUILD)/raobj/%.o,$(RASRCS))
RASO      := $(BUILD)/librover_android.so
RATEST    := $(BUILD)/test_android
RALIBS    := $(RLIBS) -levent_pthreads

$(BUILD)/raobj/%.o: rover/android/%.c rover/android/rv_android.h $(RHDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(JNI_INC) -c $< -o $@

$(RASO): $(RAOBJS) $(RLIB) $(ELIB) $(LIB)
	$(CC) -shared $(CFLAGS) $(LDFLAGS) -Wl,-z,defs $(RAOBJS) $(RLIB) $(ELIB) $(LIB) $(RALIBS) $(LDLIBS) -o $@

$(RATEST): rover/android/test_android.c $(BUILD)/raobj/rv_android.o $(RLIB) $(ELIB) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(BUILD)/raobj/rv_android.o $(RLIB) $(ELIB) $(LIB) $(RALIBS) $(LDLIBS) -o $@

android-rover-libs: $(RASO) $(RATEST)

.PHONY: android-rover compare-android asan-android valgrind-android fuzz-android android-rover-libs
android-rover:
	$(MAKE) -s BUILD=$(RVBUILD)/pic OPT="$(OPT) -fPIC" android-rover-libs
	$(RVBUILD)/pic/test_android

RUST_ANDROID_SO ?= $(RVCARGO)/debug/librover_android.so
compare-android: android-rover
	python3 -I rover/android/compare_android.py --rust $(RUST_ANDROID_SO) --c $(RVBUILD)/pic/librover_android.so

asan-android:
	$(MAKE) -s BUILD=$(RVBUILD)/asan-pic OPT="-O1 -g -fPIC -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all" \
		LDFLAGS="-fsanitize=address,undefined" android-rover-libs
	$(RVRUN) $(RVBUILD)/asan-pic/test_android

valgrind-android:
	$(MAKE) -s BUILD=$(RVBUILD)/vg-pic OPT="-O1 -g -fPIC" android-rover-libs
	$(RVG) --error-exitcode=99 $(RVBUILD)/vg-pic/test_android

# libFuzzer du pont : configuration JSON de nativeStart et chaînes de Java (rover/android/fz_android.c).
RAFZ_GRAINES := rover/android/graines
fuzz-android: $(RVFZ)/sqlite3.o
	$(MAKE) -s BUILD=$(RVBUILD) $(RVBUILD)/rgen/rl_grilles.c
	clang $(FUZZ_FLAGS) -isystem $(SQLITE_DIR) rover/android/fz_android.c rover/android/rv_android.c $(RSRCS) \
	  $(RVBUILD)/rgen/rl_grilles.c $(ESRCS) $(SRCS) $(RVFZ)/sqlite3.o $(RALIBS) -lm -o $(RVFZ)/fz_android
	@mkdir -p $(RVFZ)/corpus-android
	$(RVFZ)/fz_android -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -rss_limit_mb=2048 -artifact_prefix=$(RVFZ)/fz_android- \
	  -print_final_stats=1 $(RVFZ)/corpus-android $(RAFZ_GRAINES) > $(RVFZ)/fz_android.log 2>&1 || { tail -n 40 $(RVFZ)/fz_android.log; exit 1; }
	@echo "fz_android : $$(grep -E '^stat::number_of_executed_units' $(RVFZ)/fz_android.log | tr -s ' ') ; aucun plantage en $(FUZZ_SECONDS) s"
