# Niveau de protection du rover (mission un agent, suite, partie 2). Bibliothèque C23 sans dépendance.
# La preuve se fait sur le banc de VBS+ (c_port/vbs-plus/banc/), qui compile ces sources.
#
#   make            essais (gcc-14 par défaut ; CC=clang-18)
#   make normes     gcc-14 et clang-18, -std=c23 -Wall -Wextra -Wpedantic -Werror, essais joués
#   make asan       essais sous ASan + UBSan (clang-18)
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
CFLAGS  += $(WARN) $(OPT) -ffp-contract=off -Iinclude $(EXTRA_CFLAGS)
SRCS    := $(wildcard src/*.c)
HDRS    := $(wildcard include/rover_integrite/*.h)
NOMS    := $(patsubst tests/%.c,%,$(wildcard tests/t_*.c))
TESTS   := $(patsubst %,$(BUILD)/%,$(NOMS))

.PHONY: all test normes asan clean
all: $(TESTS)

$(BUILD)/t_%: tests/t_%.c $(SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $< $(SRCS) -lm -o $@

test: all
	@for t in $(TESTS); do $$t || exit 1; done

normes:
	$(MAKE) CC=$(GCC) BUILD=build/normes-gcc test
	$(MAKE) CC=$(CLANG) BUILD=build/normes-clang test

asan:
	$(MAKE) CC=$(CLANG) BUILD=build/asan OPT="-O1 -g" EXTRA_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" all
	@for t in $(patsubst %,build/asan/%,$(NOMS)); do ASAN_OPTIONS=detect_leaks=1 $$t || exit 1; done

clean:
	rm -rf build
