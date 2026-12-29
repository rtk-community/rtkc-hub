# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Exemples du moteur et du codec (outils de diagnostic, jamais livrés ; migration en C23,
# docs/migration-c/inventaire.md, étape 12). Portés : crates/gnss-codec/examples/ssr_corpus.rs,
# crates/gnss-engine/examples/diag_ar.rs et diag_base_nulle.rs.
#   exemples/ssr_corpus.c   tramage, types et décodage SSR d'un enregistrement RTCM
#   exemples/diag_ar.c      PPP-AR par époque sur des fichiers RINEX, SP3, CLK, BIA et ANTEX
#   exemples/diag_base_nulle.c  ligne de base nulle ou courte entre deux enregistrements RTCM
#   make check-exemples     essais sans oracle (fichier vide ; absent, argument manquant : panique)
#   make compare-exemples   le C contre le vrai exemple Rust (EX_SSR_CORPUS, construit par
#                           cargo build --release -p gnss-codec --example ssr_corpus) sur les
#                           enregistrements du vrai gnss-sim (oracle-gnss), entiers ou abîmés
#   make valgrind-exemples  comparaison réduite sous valgrind
#   make fuzz-exemples      libFuzzer (enregistrement quelconque, taille de morceau tirée)
#   make check-diag         diag_ar et diag_base_nulle : messages d'erreur sans oracle
#   make compare-diag       le C contre les vrais exemples Rust (EX_DIAG_AR, EX_DIAG_BN, construits
#                           par cargo build --release -p gnss-engine --example diag_ar --example
#                           diag_base_nulle) sur des jeux du vrai gnss-sim files (oracle-gnss)
#   make valgrind-diag      comparaison réduite sous valgrind
#   make fuzz-diag          libFuzzer de diag_base_nulle (deux enregistrements RTCM quelconques) ;
#                           diag_ar n'a pas de fuzz propre : il s'arrête à la première erreur de
#                           lecture, et ses lecteurs (RINEX, SP3, CLK, BIA, ANTEX) ont déjà le leur
EX_SSR_SRC = exemples/ssr_corpus.c src/ppp_cli.c src/query.c src/json.c src/buf.c src/log.c src/text.c src/http.c \
             src/resp.c src/auth.c src/b64.c $(CPORT_SRC)
ALL_C += exemples/ssr_corpus.c fuzz/fuzz_ssr_corpus.c
EX_SSR_CORPUS ?= ../../target/release/examples/ssr_corpus

all: $(B)/ex-ssr-corpus
$(B)/ex-ssr-corpus: $(EX_SSR_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(LDHARDEN) $(EX_SSR_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/ex-ssr-corpus-san: $(EX_SSR_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(EX_SSR_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/ex-ssr-corpus-vg: $(EX_SSR_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(EX_SSR_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_ssr_corpus: fuzz/fuzz_ssr_corpus.c exemples/ssr_corpus.c $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(filter-out exemples/%,$(EX_SSR_SRC)) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@

EX_CAS ?= 1000
.PHONY: check-exemples compare-exemples valgrind-exemples fuzz-exemples
check: check-exemples
check-exemples: $(B)/ex-ssr-corpus-san
	mkdir -p $(B)/check-exemples
	: > $(B)/check-exemples/vide.rtcm
	test "$$($(B)/ex-ssr-corpus-san $(B)/check-exemples/vide.rtcm)" = \
	  "octets 0 ; trames 0 (0 octets) ; CRC rejetés 0 ; octets écartés 0"
	$(B)/ex-ssr-corpus-san $(B)/check-exemples/absent.rtcm 2> $(B)/check-exemples/err; test $$? -eq 101
	grep -q 'lecture: Os { code: 2, kind: NotFound, message: "No such file or directory" }' $(B)/check-exemples/err
	$(B)/ex-ssr-corpus-san 2> $(B)/check-exemples/err; test $$? -eq 101
	grep -qx 'fichier RTCM attendu' $(B)/check-exemples/err
	@echo "check-exemples : 5 vérifications, 0 échec"
valgrind: valgrind-exemples
# Sortie du Rust (étape 6) : jeux faits par mh-gnss-sim (C), côté Rust figé (tools/rust_fige.py).
valgrind-exemples: $(B)/ex-ssr-corpus-vg $(B)/mh-gnss-sim-san
	$(PYTHON) -I tools/compare_exemples.py --gnss-sim $(B)/mh-gnss-sim-san --oracle $(EX_SSR_CORPUS) --c $(B)/ex-ssr-corpus-vg \
	  --cas 60 --jeux 2 --valgrind --gel $@
compare-exemples: $(B)/ex-ssr-corpus-san
	$(PYTHON) -I tools/compare_exemples.py --gnss-sim $(ORACLE_GNSS) --oracle $(EX_SSR_CORPUS) --c $(B)/ex-ssr-corpus-san \
	  --cas $(EX_CAS)
fuzz: fuzz-exemples
fuzz-exemples: $(B)/fuzz_ssr_corpus
	mkdir -p fuzz/corpus/fuzz_ssr_corpus
	$(B)/fuzz_ssr_corpus -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_ssr_corpus

# diag_ar (moteur) : crates/gnss-engine/examples/diag_ar.rs
EX_DIAG_AR_SRC = exemples/diag_ar.c src/ppp_cli.c src/query.c src/json.c src/buf.c src/log.c src/text.c \
                 src/http.c src/resp.c src/auth.c src/b64.c $(CPORT_SRC)
ALL_C += exemples/diag_ar.c
EX_DIAG_AR ?= ../../target/release/examples/diag_ar
all: $(B)/ex-diag-ar
$(B)/ex-diag-ar: $(EX_DIAG_AR_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(LDHARDEN) $(EX_DIAG_AR_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/ex-diag-ar-san: $(EX_DIAG_AR_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(EX_DIAG_AR_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/ex-diag-ar-vg: $(EX_DIAG_AR_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(EX_DIAG_AR_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@

# diag_base_nulle (moteur) : crates/gnss-engine/examples/diag_base_nulle.rs
EX_DIAG_BN_SRC = exemples/diag_base_nulle.c src/ppp_cli.c src/query.c src/json.c src/buf.c src/log.c src/text.c \
                 src/http.c src/resp.c src/auth.c src/b64.c $(CPORT_SRC)
ALL_C += exemples/diag_base_nulle.c
EX_DIAG_BN ?= ../../target/release/examples/diag_base_nulle
all: $(B)/ex-diag-base-nulle
$(B)/ex-diag-base-nulle: $(EX_DIAG_BN_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(CFLAGS) $(LDHARDEN) $(EX_DIAG_BN_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/ex-diag-base-nulle-san: $(EX_DIAG_BN_SRC) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $(EX_DIAG_BN_SRC) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/ex-diag-base-nulle-vg: $(EX_DIAG_BN_SRC) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $(EX_DIAG_BN_SRC) $(GNSS_LIB) $(HUB_LIBS) -o $@
$(B)/fuzz_diag_base_nulle: fuzz/fuzz_diag_base_nulle.c exemples/diag_base_nulle.c $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -ffp-contract=off -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(filter-out exemples/%,$(EX_DIAG_BN_SRC)) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@
ALL_C += fuzz/fuzz_diag_base_nulle.c

DIAG_CAS ?= 300
DIAG_CAS_BN ?= 150
.PHONY: check-diag compare-diag valgrind-diag fuzz-diag
check: check-diag
check-diag: $(B)/ex-diag-ar-san $(B)/ex-diag-base-nulle-san
	mkdir -p $(B)/check-diag
	: > $(B)/check-diag/vide
	$(B)/ex-diag-ar-san 2> $(B)/check-diag/err; test $$? -eq 1
	grep -qx 'Error: "usage : diag_ar OBS NAV SP3 CLK BIA ATX \[pas\]"' $(B)/check-diag/err
	$(B)/ex-diag-ar-san a b c d e f x 2> $(B)/check-diag/err; test $$? -eq 1
	grep -qx 'Error: ParseIntError { kind: InvalidDigit }' $(B)/check-diag/err
	$(B)/ex-diag-base-nulle-san 2> $(B)/check-diag/err; test $$? -eq 1
	grep -qx 'Error: "usage : diag_base_nulle BASE.rtcm ROVER.rtcm x,y,z unix"' $(B)/check-diag/err
	$(B)/ex-diag-base-nulle-san a b 1,2 0 2> $(B)/check-diag/err; test $$? -eq 1
	grep -qx 'Error: "position attendue : x,y,z"' $(B)/check-diag/err
	$(B)/ex-diag-base-nulle-san a b 1,x,3 0 2> $(B)/check-diag/err; test $$? -eq 1
	grep -qx 'Error: ParseFloatError { kind: Invalid }' $(B)/check-diag/err
	$(B)/ex-diag-base-nulle-san $(B)/check-diag/vide $(B)/check-diag/vide 1,2,3 0 > $(B)/check-diag/out
	@echo "check-diag : 6 vérifications, 0 échec"
valgrind: valgrind-diag
# Flux simulés aux conventions SSR du Rust, comme au gel (mk/ssr.mk).
valgrind-diag: $(B)/ex-diag-ar-vg $(B)/ex-diag-base-nulle-vg conventions-rust
	$(PYTHON) -I tools/compare_diag.py --gnss-sim $(CONV_RUST_BIN)/mh-gnss-sim-san --ar-rust $(EX_DIAG_AR) --ar-c $(B)/ex-diag-ar-vg \
	  --bn-rust $(EX_DIAG_BN) --bn-c $(B)/ex-diag-base-nulle-vg --cas 20 --jeux 2 --cas-bn 12 --paires 2 --valgrind --gel $@
compare-diag: $(B)/ex-diag-ar $(B)/ex-diag-base-nulle
	$(PYTHON) -I tools/compare_diag.py --gnss-sim $(ORACLE_GNSS) --ar-rust $(EX_DIAG_AR) --ar-c $(B)/ex-diag-ar \
	  --bn-rust $(EX_DIAG_BN) --bn-c $(B)/ex-diag-base-nulle --cas $(DIAG_CAS) --cas-bn $(DIAG_CAS_BN)
fuzz: fuzz-diag
fuzz-diag: $(B)/fuzz_diag_base_nulle
	mkdir -p fuzz/corpus/fuzz_diag_base_nulle
	$(B)/fuzz_diag_base_nulle -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=60 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_diag_base_nulle
