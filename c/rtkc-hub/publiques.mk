# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Preuves du cœur des pages publiques (src/publiques.c), tant qu'il n'est pas branché au hub.
# Mêmes options que le Makefile ; ce fichier disparaîtra dans le Makefile avec le branchement.
#
#   make -f publiques.mk normes    gcc-14 et clang-18, options du hub, 0 avertissement
#   make -f publiques.mk check     essais unitaires sous ASan + UBSan (fuites comprises) ; le bilan
#                                  est essayé contre une base PostgreSQL jetable (tools/base_jetable.sh)
#   make -f publiques.mk valgrind  les mêmes essais sous valgrind
#   make -f publiques.mk fuzz      libFuzzer, FUZZ_SECONDS secondes (60 par défaut) par cible
#   make -f publiques.mk mesure    tenue à 1 000 visites par seconde (cœur seul, sans réseau)
#   make -f publiques.mk tout      tout ce qui précède
SHELL   := /bin/bash
ifeq ($(origin CC),default)
CC      = gcc-14
endif
CLANG   ?= clang-18
FUZZ_SECONDS ?= 60
B       = build
STD     = c23
WARN    = -std=$(STD) -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
          -Wsign-conversion -Wvla -Walloca -Wstrict-prototypes -Wformat=2 -Werror -ffp-contract=off
HARDEN  = -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE
LDHARDEN = -pie -Wl,-z,relro,-z,now
CPPFLAGS += -Iinclude -Isrc -isystem /usr/include/postgresql
SAN     = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
VG      = valgrind --leak-check=full --errors-for-leak-kinds=all --error-exitcode=99 -q
# Migrations du hub : crates/hub/migrations tant que le hub Rust existe, puis ./migrations
# (sortie du Rust, docs/hub-c/sortie-du-rust.md) ; lues par test-publiques-bilan.
HUB_MIGRATIONS ?= $(abspath $(firstword $(wildcard migrations ../../crates/hub/migrations)))
export HUB_MIGRATIONS
FUZZ_GCC_DIR := $(patsubst %/,%,$(dir $(lastword $(sort $(wildcard /usr/lib/gcc/*/*/libstdc++.so)))))
FUZZ_CC = $(CLANG) $(if $(FUZZ_GCC_DIR),--gcc-install-dir=$(FUZZ_GCC_DIR))

PUB_SRC = src/publiques.c src/publiques_vigie.c src/publiques_rover.c src/buf.c
PUB_HDR = src/publiques.h src/publiques_vigie.h src/publiques_rover.h src/buf.h src/compat.h
PUB_C   = src/publiques.c src/publiques_vigie.c src/publiques_rover.c tests/test_publiques.c fuzz/fuzz_publiques.c tools/mesure_publiques.c \
          src/publiques_bilan.c tests/test_publiques_bilan.c fuzz/fuzz_publiques_bilan.c
# Bilan : lecture de la base (db.c, migrate.c pour les essais) et forme enregistrée (jansson).
BILAN_SRC = src/publiques_bilan.c src/publiques.c src/publiques_vigie.c src/publiques_rover.c src/db.c src/log.c src/buf.c
BILAN_HDR = src/publiques_bilan.h $(PUB_HDR) src/db.h src/log.h src/migrate.h
BILAN_LIBS = -lpq -ljansson -lcrypto -lm -lpthread
BASE    = tools/base_jetable.sh

.PHONY: tout normes check valgrind fuzz mesure
tout: normes check valgrind fuzz mesure

$(B):
	mkdir -p $(B)

normes:
	@set -e; for cc in $(CC) $(CLANG); do \
	  command -v $$cc >/dev/null || { echo "$$cc absent"; exit 1; }; \
	  for f in $(PUB_C); do \
	    $$cc $(CPPFLAGS) $(WARN) $(HARDEN) -O2 -c $$f -o /dev/null \
	      || { echo "ÉCHEC : $$cc -std=$(STD) $$f"; exit 1; }; \
	  done; \
	  echo "normes : $$cc -std=$(STD) : $(words $(PUB_C)) fichiers, 0 avertissement"; \
	done

$(B)/test-publiques-san: tests/test_publiques.c $(PUB_SRC) $(PUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_publiques.c $(PUB_SRC) -ljansson -lcrypto -lm -o $@
$(B)/test-publiques-vg: tests/test_publiques.c $(PUB_SRC) $(PUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -O1 -g tests/test_publiques.c $(PUB_SRC) -ljansson -lcrypto -lm -o $@
$(B)/test-publiques-bilan-san: tests/test_publiques_bilan.c $(BILAN_SRC) src/migrate.c $(BILAN_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_publiques_bilan.c $(BILAN_SRC) src/migrate.c $(BILAN_LIBS) -o $@
$(B)/test-publiques-bilan-vg: tests/test_publiques_bilan.c $(BILAN_SRC) src/migrate.c $(BILAN_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -O1 -g tests/test_publiques_bilan.c $(BILAN_SRC) src/migrate.c $(BILAN_LIBS) -o $@
$(B)/fuzz_publiques_bilan: fuzz/fuzz_publiques_bilan.c $(BILAN_SRC) $(BILAN_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all fuzz/fuzz_publiques_bilan.c $(BILAN_SRC) $(BILAN_LIBS) -o $@
$(B)/fuzz_publiques: fuzz/fuzz_publiques.c $(PUB_SRC) $(PUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all fuzz/fuzz_publiques.c $(PUB_SRC) -ljansson -lcrypto -lm -o $@
# Binaire de mesure : options du binaire de production (-O2, durci).
$(B)/mesure-publiques: tools/mesure_publiques.c $(PUB_SRC) $(PUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(HARDEN) -O2 -g $(LDHARDEN) tools/mesure_publiques.c $(PUB_SRC) -lcrypto -lm -o $@

check: $(B)/test-publiques-san $(B)/test-publiques-bilan-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-publiques-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(BASE) $(B)/test-publiques-bilan-san

valgrind: $(B)/test-publiques-vg $(B)/test-publiques-bilan-vg
	$(VG) $(B)/test-publiques-vg
	$(BASE) $(VG) $(B)/test-publiques-bilan-vg

FUZZ_PUB = fuzz_publiques fuzz_publiques_bilan
fuzz: $(addprefix $(B)/,$(FUZZ_PUB))
	@for t in $(FUZZ_PUB); do \
	  mkdir -p fuzz/corpus/$$t; \
	  echo "== $$t ($(FUZZ_SECONDS) s)"; \
	  $(B)/$$t -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -timeout=10 -rss_limit_mb=2048 \
	    -print_final_stats=1 fuzz/corpus/$$t fuzz/seeds/$$t 2>&1 | \
	    grep -E 'stat::number_of_executed_units|ERROR|SUMMARY|Done' ; \
	  test $${PIPESTATUS[0]} -eq 0 || exit 1; \
	done

mesure: $(B)/mesure-publiques
	$(B)/mesure-publiques
