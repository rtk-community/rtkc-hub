# VBS+ : banc de mesure et (étapes suivantes) moteur, au-dessus des modules portés de c_port/.
# Rien de c_port/ n'est modifié : ses trois bibliothèques sont construites par son Makefile,
# dans un dossier de ce répertoire.
#
#   make            banc et essais (gcc-14 par défaut ; CC=clang-18 pour clang 18)
#   make test       essais propres au C
#   make normes     tout compilé avec gcc-14 et clang-18, 0 avertissement, essais joués
#   make asan       essais et un passage court du banc sous ASan + UBSan (clang-18)
#   make fuzz       libFuzzer (clang-18, ASan + UBSan), FUZZ_SECONDS=30 par cible
#   make banc       tous les passages du banc (long), puis resultats/reference.md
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
CFLAGS  += $(WARN) $(OPT) -ffp-contract=off -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include $(EXTRA_CFLAGS)
LDLIBS  += -lm

LIBS    := $(BASE)/libgnss_vrs.a $(BASE)/libgnss_engine.a $(BASE)/libgnss_codec.a
BSRCS   := banc/vp_mesures.c banc/vp_scene.c banc/vp_voies.c banc/vp_reseau.c banc/vp_reel.c banc/vp_rinex2.c banc/vp_rover2.c banc/vp_perturber.c
SSRCS   := $(wildcard src/*.c)
# PPP-RTK (c_port/ppp-rtk) : la station virtuelle d'état est une voie du banc.
PSRCS   := $(wildcard ../ppp-rtk/src/*.c)
# Niveau de protection du rover (c_port/rover-integrite) : calculé et prouvé sur la voie vbs+.
RSRCS   := $(wildcard ../rover-integrite/src/*.c)
BOBJS   := $(patsubst banc/%.c,$(BUILD)/obj/%.o,$(BSRCS)) $(patsubst src/%.c,$(BUILD)/obj/%.o,$(SSRCS)) \
           $(patsubst ../ppp-rtk/src/%.c,$(BUILD)/obj/%.o,$(PSRCS)) $(patsubst ../rover-integrite/src/%.c,$(BUILD)/obj/%.o,$(RSRCS))
HDRS    := $(wildcard banc/*.h) $(wildcard tests/*.h) $(wildcard include/vbs_plus/*.h) $(wildcard ../ppp-rtk/include/ppp_rtk/*.h) $(wildcard ../rover-integrite/include/rover_integrite/*.h) $(wildcard ../include/*/*.h)
BANC    := $(BUILD)/vp_banc
TESTS   := $(BUILD)/t_banc $(BUILD)/t_veille $(BUILD)/t_fabrique $(BUILD)/t_krigeage $(BUILD)/t_sortie $(BUILD)/t_telemetrie $(BUILD)/t_hauteur $(BUILD)/t_reel $(BUILD)/t_rover2 $(BUILD)/t_adapt $(BUILD)/t_commune $(BUILD)/t_brouillage $(BUILD)/t_horloge

.PHONY: all test normes asan fuzz banc clean bibliotheques
FUZZ_SECONDS ?= 30
# libFuzzer se lie à la bibliothèque C++ de GCC. Si le dernier GCC installé n'a pas la sienne
# (gcc-14 sans g++-14), clang ne la trouve pas : on lui désigne alors celle de GCC 13.
GCC_LIBS := /usr/lib/gcc/x86_64-linux-gnu
FUZZ_GCC ?= $(shell test -e $(GCC_LIBS)/14/libstdc++.so || { test -e $(GCC_LIBS)/13/libstdc++.so && echo --gcc-install-dir=$(GCC_LIBS)/13; })

all: $(BANC) $(TESTS)

# Les bibliothèques de c_port/, construites par son Makefile dans notre dossier.
bibliotheques:
	$(MAKE) -C .. CC=$(CC) CSTD=$(CSTD) OPT="$(OPT)" EXTRA_CFLAGS="$(EXTRA_CFLAGS)" BUILD=vbs-plus/$(BASE) \
		vbs-plus/$(BASE)/libgnss_codec.a vbs-plus/$(BASE)/libgnss_engine.a vbs-plus/$(BASE)/libgnss_vrs.a
$(LIBS): bibliotheques ;

$(BUILD)/obj/%.o: banc/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: ../ppp-rtk/src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: ../rover-integrite/src/%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/t_%.o: tests/t_%.c $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BANC): $(BUILD)/obj/vp_banc.o $(BOBJS) $(LIBS)
	$(CC) $(CFLAGS) $(LDFLAGS) $(BUILD)/obj/vp_banc.o $(BOBJS) $(LIBS) $(LDLIBS) -o $@

$(BUILD)/t_%: $(BUILD)/obj/t_%.o $(BOBJS) $(LIBS)
	$(CC) $(CFLAGS) $(LDFLAGS) $< $(BOBJS) $(LIBS) $(LDLIBS) -o $@

# Un essai refuse la mémoire à vp_tropo.c, une allocation après l'autre.
$(BUILD)/t_fabrique: LDFLAGS += -Wl,--wrap=malloc

# Un essai refuse à la veille d'agrandir sa liste d'événements.
$(BUILD)/t_veille: LDFLAGS += -Wl,--wrap=realloc

# Un passage court dont le journal des métriques s'écrit (code 0), puis le même sur un disque plein simulé : vp_banc
# doit rendre le code 1 et le dire.
PASSAGE_JOURNAL = $(BANC) jouer --scenario calme --maille 30 --graine 1 --distances 12.5 --chauffe 60 --duree 60 \
	--sortie $(BUILD)/journal.txt --metriques

test: all
	$(BUILD)/t_banc
	$(BUILD)/t_veille
	$(BUILD)/t_fabrique
	$(BUILD)/t_krigeage
	$(BUILD)/t_sortie
	$(BUILD)/t_telemetrie
	$(PASSAGE_JOURNAL) $(BUILD)/journal.jsonl
	test -s $(BUILD)/journal.jsonl
	$(PASSAGE_JOURNAL) /dev/full 2> $(BUILD)/journal-plein.txt; test $$? -eq 1
	grep 'journal des métriques incomplet' $(BUILD)/journal-plein.txt
	$(BUILD)/t_hauteur
	$(BUILD)/t_reel
	$(BUILD)/t_rover2
	$(BUILD)/t_adapt
	$(BUILD)/t_commune
	$(BUILD)/t_brouillage
	$(BUILD)/t_horloge

normes:
	$(MAKE) CC=$(GCC) BUILD=build/normes-gcc test
	$(MAKE) CC=$(CLANG) BUILD=build/normes-clang test

asan:
	$(MAKE) CC=$(CLANG) BUILD=build/asan OPT="-O1 -g" \
		EXTRA_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" all
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_banc
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_veille
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_fabrique
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_krigeage
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_sortie
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_telemetrie
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_hauteur
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_reel
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_rover2
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_adapt
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_commune
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_brouillage
	ASAN_OPTIONS=detect_leaks=1 build/asan/t_horloge
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario coupure --maille 30 --graine 1 \
		--distances 2.5,12.5 --chauffe 200 --duree 1300 --sortie build/asan/passage.txt
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario calme --maille 30 --graine 1 \
		--distances 2.5,12.5 --chauffe 700 --duree 400 --alterner-ancre 30 \
		--silence 0,150,120 --sortie build/asan/passage-continuite.txt --journal
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario derive --facteur 20 --direction haut --maille 30 \
		--graine 1 --distances 12.5 --temoin 5 --temoin-portee 6 --temoin-par-base --temoin-biais-n 120 \
		--temoin-sans-garde --chauffe 700 --duree 900 --sortie build/asan/passage-temoin.txt --journal
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario agitee --maille 30 --graine 1 \
		--distances 36,45 --hors-reseau --chauffe 900 --duree 400 --sortie build/asan/passage-bord.txt --journal
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario calme --maille 95 --graine 1 \
		--distances 25,53 --sans-centre --chauffe 900 --duree 400 --sortie build/asan/passage-trou.txt --journal
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario coupure --maille 60 --graine 1 \
		--distances 17.5,34 --relief 800 --relief-rover 600 --altitude --krigeage-partout --chauffe 700 --duree 900 \
		--sortie build/asan/passage-atmosphere.txt --journal
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario coupure --maille 60 --graine 1 \
		--distances 17.5,34 --rtcm --chauffe 700 --duree 900 --metriques build/asan/metriques.jsonl \
		--etat build/asan/etat.json --sortie build/asan/passage-sortie.txt --journal
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario calme --maille 30 --graine 1 \
		--distances 12.5 --chauffe 700 --duree 900 --sauts-cycles 120 --hauteur 0.045 --hauteur-tropo-tenue \
		--sortie build/asan/passage-pistes.txt --journal
	ASAN_OPTIONS=detect_leaks=1 build/asan/vp_banc jouer --scenario calme --maille 95 --graine 1 \
		--distances 5,53 --sans-centre --chauffe 900 --duree 300 --ppp-rtk secours \
		--sortie build/asan/passage-etat.txt --journal

fuzz:
	$(MAKE) CC=$(CLANG) BUILD=build/fuzz OPT="-O1 -g" \
		EXTRA_CFLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all" bibliotheques
	@mkdir -p build/fuzz/corpus-table
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_table.c $(BSRCS) $(SSRCS) $(PSRCS) $(RSRCS) build/fuzz/base/libgnss_vrs.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_table
	build/fuzz/fz_table -max_total_time=$(FUZZ_SECONDS) -max_len=4096 build/fuzz/corpus-table fuzz/graines
	@mkdir -p build/fuzz/corpus-reseau
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_reseau.c $(BSRCS) $(SSRCS) $(PSRCS) $(RSRCS) build/fuzz/base/libgnss_vrs.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_reseau
	build/fuzz/fz_reseau -max_total_time=$(FUZZ_SECONDS) -max_len=4096 build/fuzz/corpus-reseau fuzz/graines-reseau
	@mkdir -p build/fuzz/corpus-krigeage
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_krigeage.c src/vp_krigeage.c -lm -o build/fuzz/fz_krigeage
	build/fuzz/fz_krigeage -max_total_time=$(FUZZ_SECONDS) -max_len=1024 build/fuzz/corpus-krigeage
	@mkdir -p build/fuzz/corpus-flux
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_flux.c src/vp_flux.c build/fuzz/base/libgnss_engine.a \
		build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_flux
	build/fuzz/fz_flux -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -dict=fuzz/flux.dict build/fuzz/corpus-flux
	@mkdir -p build/fuzz/corpus-reel
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_reel.c $(BSRCS) $(SSRCS) $(PSRCS) $(RSRCS) build/fuzz/base/libgnss_vrs.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_reel
	build/fuzz/fz_reel -max_total_time=$(FUZZ_SECONDS) -max_len=8192 -dict=fuzz/reel.dict build/fuzz/corpus-reel fuzz/graines-reel

	@mkdir -p build/fuzz/corpus-rover2
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_rover2.c $(BSRCS) $(SSRCS) $(PSRCS) $(RSRCS) build/fuzz/base/libgnss_vrs.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_rover2
	build/fuzz/fz_rover2 -max_total_time=$(FUZZ_SECONDS) -max_len=1024 build/fuzz/corpus-rover2
	@mkdir -p build/fuzz/corpus-horloge
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_horloge.c $(BSRCS) $(SSRCS) $(PSRCS) $(RSRCS) build/fuzz/base/libgnss_vrs.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_horloge
	build/fuzz/fz_horloge -max_total_time=$(FUZZ_SECONDS) -max_len=512 build/fuzz/corpus-horloge

	@mkdir -p build/fuzz/corpus-adapt
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_adapt.c src/vp_adapt.c src/vp_commune.c build/fuzz/base/libgnss_engine.a \
		build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_adapt
	build/fuzz/fz_adapt -max_total_time=$(FUZZ_SECONDS) -max_len=2048 build/fuzz/corpus-adapt
	@mkdir -p build/fuzz/corpus-profils
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -Ibanc -I../ppp-rtk/include -I../rover-integrite/include -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_profils.c $(BSRCS) $(SSRCS) $(PSRCS) $(RSRCS) build/fuzz/base/libgnss_vrs.a \
		build/fuzz/base/libgnss_engine.a build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_profils
	build/fuzz/fz_profils -max_total_time=$(FUZZ_SECONDS) -max_len=64 build/fuzz/corpus-profils fuzz/graines-profils

	@mkdir -p build/fuzz/corpus-brouillage
	$(CLANG) $(WARN) -O1 -g -ffp-contract=off -I../include -Iinclude -Ibanc -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(FUZZ_GCC) fuzz/fz_brouillage.c src/vp_brouillage.c banc/vp_perturber.c build/fuzz/base/libgnss_engine.a \
		build/fuzz/base/libgnss_codec.a -lm -o build/fuzz/fz_brouillage
	build/fuzz/fz_brouillage -max_total_time=$(FUZZ_SECONDS) -max_len=4096 build/fuzz/corpus-brouillage

banc: all
	BANC=$(BANC) sh banc/lancer.sh

clean:
	rm -rf build
