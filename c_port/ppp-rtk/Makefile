# PPP-RTK régional (mission un agent, suite) : modèle d'atmosphère, état du réseau, messages, station
# virtuelle fabriquée depuis l'état. S'appuie sur les modules portés de c_port/ et sur c_port/vbs-plus/,
# sans les modifier. Le banc de mesure est celui de VBS+ (c_port/vbs-plus/banc/).
#
#   make            essais (gcc-14 par défaut ; CC=clang-18 pour clang 18)
#   make test       essais propres au C
#   make normes     gcc-14 et clang-18, -std=c23 -Wall -Wextra -Wpedantic -Werror, essais joués
#   make asan       essais sous ASan + UBSan (clang-18)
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
CFLAGS  += $(WARN) $(OPT) -ffp-contract=off -I../include -Iinclude -I../vbs-plus/include -I../vbs-plus/banc $(EXTRA_CFLAGS)
LDLIBS  += -lm

LIBS    := $(BASE)/libgnss_vrs.a $(BASE)/libgnss_engine.a $(BASE)/libgnss_codec.a
PSRCS   := $(wildcard src/*.c)
VSRCS   := $(wildcard ../vbs-plus/src/*.c)
# La scène simulée du banc de VBS+ sert aux essais de bout en bout.
BSRCS   := ../vbs-plus/banc/vp_scene.c
OBJS    := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(PSRCS)) $(patsubst ../vbs-plus/src/%.c,$(BUILD)/obj/v_%.o,$(VSRCS)) \
           $(patsubst ../vbs-plus/banc/%.c,$(BUILD)/obj/b_%.o,$(BSRCS))
HDRS    := $(wildcard include/ppp_rtk/*.h) $(wildcard ../vbs-plus/include/vbs_plus/*.h) $(wildcard ../vbs-plus/banc/*.h) $(wildcard ../include/*/*.h)
NOMS    := $(patsubst tests/%.c,%,$(wildcard tests/t_*.c))
TESTS   := $(patsubst %,$(BUILD)/%,$(NOMS))
FUZZ_SECONDS ?= 30
GCC_LIBS := /usr/lib/gcc/x86_64-linux-gnu
FUZZ_GCC ?= $(shell test -e $(GCC_LIBS)/14/libstdc++.so || { test -e $(GCC_LIBS)/13/libstdc++.so && echo --gcc-install-dir=$(GCC_LIBS)/13; })

.PHONY: all test normes asan fuzz clean bibliotheques
.SECONDARY:

all: $(TESTS)

bibliotheques:
	$(MAKE) -C .. CC=$(CC) CSTD=$(CSTD) OPT="$(OPT)" EXTRA_CFLAGS="$(EXTRA_CFLAGS)" BUILD=ppp-rtk/$(BASE) \
		ppp-rtk/$(BASE)/libgnss_codec.a ppp-rtk/$(BASE)/libgnss_engine.a ppp-rtk/$(BASE)/libgnss_vrs.a
$(LIBS): bibliotheques ;

$(BUILD)/obj/%.o: src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/v_%.o: ../vbs-plus/src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/b_%.o: ../vbs-plus/banc/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/t_%.o: tests/t_%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/t_%: $(BUILD)/obj/t_%.o $(OBJS) $(LIBS)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(OBJS) $(LIBS) $(LDLIBS) -o $@

test: all
	@for t in $(TESTS); do $$t || exit 1; done

normes:
	$(MAKE) CC=$(GCC) BUILD=build/normes-gcc test
	$(MAKE) CC=$(CLANG) BUILD=build/normes-clang test

asan:
	$(MAKE) CC=$(CLANG) BUILD=build/asan OPT="-O1 -g" \
		EXTRA_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" all
	@for t in $(patsubst %,build/asan/%,$(NOMS)); do ASAN_OPTIONS=detect_leaks=1 $$t || exit 1; done

fuzz:
	$(MAKE) CC=$(CLANG) BUILD=build/fuzz OPT="-O1 -g" \
		EXTRA_CFLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all" bibliotheques
	@for f in $(patsubst fuzz/%.c,%,$(wildcard fuzz/fz_*.c)); do \
		mkdir -p build/fuzz/corpus-$$f; \
		$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -I../vbs-plus/include -I../vbs-plus/banc -fsanitize=fuzzer,address,undefined \
			-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/$$f.c $(PSRCS) $(VSRCS) build/fuzz/base/libgnss_vrs.a \
			build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/$$f || exit 1; \
		build/fuzz/$$f -max_total_time=$(FUZZ_SECONDS) -max_len=4096 build/fuzz/corpus-$$f || exit 1; \
	done

clean:
	rm -rf build
