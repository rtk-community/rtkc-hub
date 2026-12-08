# Contrôle croisé de récepteurs sur une même antenne (2 à 4 flux RTCM enregistrés), au-dessus des
# modules portés de c_port/ (moteur, codec, Station). Rien de c_port/ n'est modifié : ses
# bibliothèques sont construites par son Makefile, dans un dossier de ce répertoire.
#
#   make            outils et essais (gcc-14 par défaut ; CC=clang-18 pour clang 18)
#   make test       essais propres au C (flux fabriqués par le simulateur du moteur)
#   make normes     tout compilé avec gcc-14 et clang-18, 0 avertissement, essais joués
#   make asan       essais sous ASan + UBSan (clang-18), fuites comprises
#   make valgrind   essais sous valgrind (--leak-check=full, code 99 à la moindre erreur)
#   make fuzz       libFuzzer (clang-18, ASan + UBSan), FUZZ_SECONDS=30 par cible
#   make clean

CC      ?= gcc-14
ifeq ($(origin CC),default)
CC      := gcc-14
endif
CLANG   ?= clang-18
GCC     ?= gcc-14
CSTD    ?= c23
WARN    := -std=$(CSTD) -Wall -Wextra -Wpedantic -Werror
OPT     ?= -O2
BUILD   ?= build/$(CC)
BASE    := $(BUILD)/base
CFLAGS  += $(WARN) $(OPT) -ffp-contract=off -I../include -Iinclude $(EXTRA_CFLAGS)
LDLIBS  += -lcrypto -lz -lm

LIBS    := $(BASE)/libstation.a $(BASE)/libgnss_engine.a $(BASE)/libgnss_codec.a
SRCS    := $(wildcard src/*.c)
OBJS    := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(SRCS))
HDRS    := $(wildcard include/controle_recepteurs/*.h) $(wildcard ../include/*/*.h)
OUTILS  := $(BUILD)/controle-recepteurs $(BUILD)/fabriquer-recepteurs
TESTS   := $(BUILD)/t_controle $(BUILD)/t_seuils

.PHONY: all test normes asan valgrind fuzz clean bibliotheques
FUZZ_SECONDS ?= 30
GCC_LIBS := /usr/lib/gcc/x86_64-linux-gnu
FUZZ_GCC ?= $(shell test -e $(GCC_LIBS)/14/libstdc++.so || { test -e $(GCC_LIBS)/13/libstdc++.so && echo --gcc-install-dir=$(GCC_LIBS)/13; })

all: $(OUTILS) $(TESTS)

bibliotheques:
	$(MAKE) -C .. CC=$(CC) CSTD=$(CSTD) OPT="$(OPT)" EXTRA_CFLAGS="$(EXTRA_CFLAGS)" BUILD=controle-recepteurs/$(BASE) \
		controle-recepteurs/$(BASE)/libgnss_codec.a controle-recepteurs/$(BASE)/libgnss_engine.a \
		controle-recepteurs/$(BASE)/libstation.a
$(LIBS): bibliotheques ;

$(BUILD)/obj/%.o: src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/o_%.o: outils/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/t_%.o: tests/t_%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/controle-recepteurs: $(BUILD)/obj/o_controle_recepteurs.o $(OBJS) $(LIBS)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(OBJS) $(LIBS) $(LDLIBS) -o $@

$(BUILD)/fabriquer-recepteurs: $(BUILD)/obj/o_fabriquer_recepteurs.o $(OBJS) $(LIBS)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(OBJS) $(LIBS) $(LDLIBS) -o $@

$(BUILD)/t_%: $(BUILD)/obj/t_%.o $(OBJS) $(LIBS)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(OBJS) $(LIBS) $(LDLIBS) -o $@

test: all
	$(BUILD)/t_seuils
	$(BUILD)/t_controle
	sh tests/outils.sh $(BUILD)

normes:
	$(MAKE) CC=$(GCC) BUILD=build/normes-gcc test
	$(MAKE) CC=$(CLANG) BUILD=build/normes-clang test

asan:
	$(MAKE) CC=$(CLANG) BUILD=build/asan OPT="-O1 -g" \
		EXTRA_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" all
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 build/asan/t_seuils
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 build/asan/t_controle
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 sh tests/outils.sh build/asan

valgrind:
	$(MAKE) CC=$(GCC) BUILD=build/valgrind OPT="-O1 -g" all
	valgrind --leak-check=full --errors-for-leak-kinds=all --error-exitcode=99 -q build/valgrind/t_seuils
	CR_COURT=1 valgrind --leak-check=full --errors-for-leak-kinds=all --error-exitcode=99 -q build/valgrind/t_controle
	VALGRIND="valgrind --leak-check=full --errors-for-leak-kinds=all --error-exitcode=99 -q" sh tests/outils.sh build/valgrind

fuzz:
	$(MAKE) CC=$(CLANG) BUILD=build/fuzz OPT="-O1 -g" \
		EXTRA_CFLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all" bibliotheques
	@mkdir -p build/fuzz/corpus-flux build/fuzz/corpus-seuils
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_flux.c $(SRCS) build/fuzz/base/libstation.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a $(LDLIBS) -o build/fuzz/fz_flux
	build/fuzz/fz_flux -max_total_time=$(FUZZ_SECONDS) -max_len=16384 build/fuzz/corpus-flux
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_seuils.c $(SRCS) build/fuzz/base/libstation.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a $(LDLIBS) -o build/fuzz/fz_seuils
	build/fuzz/fz_seuils -max_total_time=$(FUZZ_SECONDS) -max_len=13000 build/fuzz/corpus-seuils fuzz/graines-seuils

clean:
	rm -rf build
