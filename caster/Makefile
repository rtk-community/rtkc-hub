# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Cibles : all (binaire durci build/caster), normes, test, asan, valgrind, fuzz, clean ; banc
# (comparaison avec le caster de référence : son binaire, ou ses transcriptions enregistrées ;
# banc-reference est joué en CI : voir banc/README.md) ; banc-attendus (ce caster contre ses
# propres transcriptions figées, banc/gel/, joué en CI) et banc-gel (les refaire) ; analyse et afl (analyse statique et
# AFL++ : voir docs/analyse-statique.md) ; banc-wasm (choix du moteur WebAssembly, hors du
# caster : voir docs/extensions/wasm-moteur.md) ; charge-ci (joué en CI), charge-locale et
# charge-actuel (générateur de charge NTRIP : voir docs/banc-charge.md).
# Voir AGENTS.md § 2 et § 3.

CC_GCC   ?= gcc-14
CC_CLANG ?= clang-18
FUZZ_SECONDS ?= 60
# Ports des essais du service, sur 127.0.0.1 : dix ports par série à partir de cette base (test :
# base à base + 9, asan : + 10 à + 19, valgrind : + 20 à + 29 ; les trois peuvent tourner en même
# temps). Deux séries lancées en même temps sur la même machine (deux copies du dépôt) prennent
# deux bases écartées d'au moins 32 (`charge-ci` prend + 30 et + 31) :
# `make test CASTER_ESSAI_PORT=24300`, ou la même variable dans l'environnement.
CASTER_ESSAI_PORT ?= 24200
PORT_ESSAIS := $(strip $(CASTER_ESSAI_PORT))
ifneq ($(words $(PORT_ESSAIS)),1)
$(error CASTER_ESSAI_PORT : un numéro de port attendu, de 1024 à 65500)
endif
ifneq ($(subst 0,,$(subst 1,,$(subst 2,,$(subst 3,,$(subst 4,,$(subst 5,,$(subst 6,,$(subst 7,,$(subst 8,,$(subst 9,,$(PORT_ESSAIS))))))))))),)
$(error CASTER_ESSAI_PORT : un numéro de port attendu, de 1024 à 65500)
endif
ifneq ($(shell [ $(PORT_ESSAIS) -ge 1024 ] && [ $(PORT_ESSAIS) -le 65500 ] && echo oui),oui)
$(error CASTER_ESSAI_PORT : un numéro de port attendu, de 1024 à 65500)
endif
PORT_TEST     := $(PORT_ESSAIS)
PORT_ASAN     := $(shell expr $(PORT_ESSAIS) + 10)
PORT_VALGRIND := $(shell expr $(PORT_ESSAIS) + 20)

B := build

NORMES := -std=c23 -Wall -Wextra -Wpedantic -Werror
AVERT  := -Wshadow -Wconversion -Wvla -Wformat=2 -Wmissing-prototypes -Wstrict-prototypes \
          -Wcast-qual -Wundef
DURCI  := -O2 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE
DURCI_LD := -pie -Wl,-z,relro,-z,now
SAN    := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
# -isystem src/api/genere : en-têtes générés de l'API Protobuf (voir PB_* plus bas) ; WAMR_INC :
# en-tête du moteur WebAssembly (voir WAMR_* plus bas).
INC    = -Isrc -isystem src/api/genere $(WAMR_INC)
# libevent_extra : client HTTP (evhttp) et résolution de noms (evdns) de l'écriture ClickHouse.
# TLS des écoutes (étape 9) : bufferevents OpenSSL de libevent (libevent_openssl) et libssl.
LIBS   := -levent_openssl -lssl -lcrypto -lcrypt -ljansson -levent_core -levent_extra -lprotobuf-c -lm -lpthread
# nats.c (Apache-2.0) pour caster-nats seulement, construit par outils/nats.sh à une version figée
# (empreinte vérifiée) ; ses en-têtes en -isystem : make normes ne s'applique qu'à notre code.
NATS     := $(B)/tiers/nats
NATS_LIB := $(NATS)/lib/libnats_static.a
NATS_INC := -isystem $(NATS)/include
NATS_LIBS := $(NATS_LIB) -lssl -lcrypto -ljansson -lpthread
# API d'administration en Protobuf (docs/extensions/modules-externes.md § 3) : protobuf-c 1.4.1
# (paquet Ubuntu libprotobuf-c-dev). Fichiers C générés par protoc-c, versionnés dans
# src/api/genere/ (construire ne demande aucun outil C++) ; refaits par `make protobuf`. Pas
# écrits pour ce dépôt : compilés à part (options de durcissement, hors de make normes), leurs
# en-têtes en -isystem.
PB_PROTO := proto/caster_admin.proto
PB_DOSSIER := src/api/genere
PB_C     := $(PB_DOSSIER)/caster_admin.pb-c.c
PB_INC   := -isystem $(PB_DOSSIER)
PROTOC_C_VERSION := protobuf-c 1.4.1
# Options du code généré : C11, mêmes durcissements (et sanitiseurs) que la variante qui le lie.
PB_STD   := -std=c11 -Wall -Wextra -Werror
PB_O     = $(B)/pb/$(1)/caster_admin.pb-c.o
# Moteur WebAssembly WAMR 2.4.6 (Apache-2.0 WITH LLVM-exception ; docs/extensions/wasm-moteur.md
# § 5) : source récupérée et vérifiée (commit, empreinte du contenu) par banc/wasm/sources.sh,
# bibliothèque construite par outils/wamr.sh, une par jeu d'options : prod (gcc-14 durci : build/caster,
# essais sous test et valgrind), asan, fuzz. Dossier fixe, hors de $(B) : l'analyse (B=build/analyse/obj)
# reprend la même, et ne la compile pas avec l'analyseur (le code du moteur n'est pas le nôtre ;
# CC_WAMR n'est pas CC_GCC pour la même raison). En-têtes en -isystem : make normes ne s'applique
# qu'à notre code.
WAMR      := build/tiers
WAMR_INC  := -isystem $(WAMR)/sources/wamr-src/core/iwasm/include
WAMR_LIB   = $(WAMR)/wamr-$(1)/libiwasm.a
CC_WAMR   ?= gcc-14
# Modules WebAssembly des essais (tests/wasm/*.c) : compilés ici par clang-18 pour wasm32, sans
# libc ; -mcpu=mvp : le jeu d'instructions de base seulement (pas de mémoire en bloc, d'extension
# de signe, de SIMD, ni de types de référence), la plus petite surface du lecteur et de
# l'interprète que les essais touchent. Une page de 64 Kio au départ, pile de 8 Kio en tête.
WASM_CC   := $(CC_CLANG) --target=wasm32 -mcpu=mvp -std=c23 -Wall -Wextra -Wpedantic -Werror -O2 -nostdlib \
             -ffreestanding -fno-builtin -Wl,--no-entry -Wl,--stack-first -Wl,-z,stack-size=8192 \
             -Wl,--initial-memory=65536
MODULES_WASM := regle filtre import
IMPORTS_LIBRES := -Wl,--allow-undefined

MODULES   := src/commun/erreur.c src/commun/nombre.c src/commun/fichier.c src/commun/gga.c src/config/yaml.c \
             src/config/config.c src/config/schema.c src/acces/shacrypt.c src/acces/xcrypt.c src/acces/auth.c src/acces/blocklist.c \
             src/acces/comptes.c src/acces/bannissement.c src/acces/sessions.c src/acces/gardes.c \
             src/table/sourcetable.c src/table/filtre.c src/config/fichiers.c \
             src/journal/journal.c src/journal/refus.c src/http/requete.c src/http/chunked.c src/rtcm/decoupe.c \
             src/rtcm/msm.c src/rtcm/filtre.c \
             src/net/adresse.c src/net/quota.c src/net/tampon.c src/net/tls.c src/ntrip/reponse.c src/ntrip/diffusion.c \
             src/ntrip/connexion.c src/ntrip/acces.c src/ntrip/evenements.c src/ntrip/near.c src/ntrip/vbs.c src/ntrip/service.c \
             src/amont/amont.c src/ntrip/amont.c \
             src/near/near.c src/near/vbs.c src/admin/metriques.c src/admin/virtuels.c src/admin/api.c src/ntrip/admin.c \
             src/ntrip/api.c src/ntrip/virtuels.c \
             src/evt/evt.c src/evt/prise.c src/evt/totaux.c src/evt/gelf.c src/admin/historique.c \
             src/ntrip/historique.c src/stats/lot.c src/stats/clickhouse.c src/api/etat.c src/api/pb.c src/ntrip/api_pb.c \
             src/wasm/moteur.c src/ntrip/wasm.c
PRINCIPAL := src/main.c
# caster-nats (docs/extensions/caster-nats.md) : second exécutable, hors du processus du caster.
NATS_PRINCIPAL := src/nats/caster_nats.c
NATS_MODULES := src/nats/relais.c src/commun/erreur.c src/commun/nombre.c src/commun/fichier.c \
                src/config/yaml.c src/evt/evt.c
# caster-reprise (docs/reprise.md) : outil à part, reprise du dossier de l'ancien caster.
REPRISE_PRINCIPAL := src/reprise/caster_reprise.c
REPRISE_MODULES := src/reprise/rapport.c src/reprise/ancien.c src/reprise/plan.c
HARNAIS   := tests/harnais.c
ESSAIS    := test_yaml test_config test_sourcetable test_auth test_blocklist test_filtre test_fichiers \
             test_requete test_chunked test_rtcm test_adresse test_reponse test_tampon test_comptes \
             test_bannissement test_gardes test_evt test_relais test_totaux test_near test_vbs test_journal test_bornes test_msm \
             test_metriques test_virtuels test_historique test_gelf test_charge test_amont test_reprise test_api test_clickhouse test_schema test_tls \
             test_api_pb test_wasm test_refus
CIBLES_FUZZ := fuzz_yaml fuzz_config fuzz_sourcetable fuzz_auth fuzz_blocklist fuzz_filtre \
               fuzz_requete fuzz_chunked fuzz_rtcm fuzz_proxy fuzz_comptes fuzz_evt fuzz_relais \
               fuzz_totaux fuzz_near fuzz_vbs fuzz_msm fuzz_metriques fuzz_virtuels fuzz_journal fuzz_amont fuzz_reprise fuzz_api fuzz_clickhouse \
               fuzz_api_pb fuzz_wasm_charger fuzz_wasm_appel
# Générateur de charge NTRIP (docs/banc-charge.md) : programme à part, jamais lié au caster.
CHARGE_C  := tests/charge_ntrip.c tests/charge_outils.c
TOUS_C    := tests/charge_near.c $(CHARGE_C) tests/resolveur.c tests/minuterie.c $(MODULES) $(PRINCIPAL) $(NATS_PRINCIPAL) src/nats/relais.c $(REPRISE_PRINCIPAL) $(REPRISE_MODULES) $(HARNAIS) $(ESSAIS:%=tests/%.c) $(CIBLES_FUZZ:%=fuzz/%.c)
ENTETES   := $(wildcard src/*/*.h src/*.h tests/*.h)
WASM_ESSAIS := $(MODULES_WASM:%=$(B)/wasm/%.wasm)

# Les sanitiseurs sortent avec 99 : un essai qui attend le code 1 ne peut pas masquer un défaut.
ASAN_ENV := ASAN_OPTIONS=detect_leaks=1:exitcode=99:halt_on_error=1 \
            UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=99
VALGRIND := valgrind -q --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all
# Essais unitaires : --error-exitcode=1. Binaire : 99, pour la même raison qu'au-dessus.
VALGRIND_ESSAIS := $(VALGRIND) --error-exitcode=1
VALGRIND_BINAIRE := $(VALGRIND) --error-exitcode=99

.PHONY: all normes test asan valgrind fuzz clean banc banc-oracle banc-attendus banc-reference banc-gel analyse afl charge-near banc-wasm \
        charge-ci charge-locale charge-pi-simule charge-actuel schema protobuf preuves preuves-asan preuves-valgrind preuves-rouge image

all: $(B)/caster $(B)/caster-nats $(B)/caster-reprise

$(B)/caster: $(PRINCIPAL) $(MODULES) $(ENTETES) $(call PB_O,prod) $(call WAMR_LIB,prod)
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(INC) $(PRINCIPAL) $(MODULES) $(call PB_O,prod) $(call WAMR_LIB,prod) $(DURCI_LD) \
		$(LIBS) -o $@

# Code généré de l'API Protobuf, une fois par variante (prod, test, asan, fuzz).
$(call PB_O,prod): $(PB_C) $(PB_DOSSIER)/caster_admin.pb-c.h
	@mkdir -p $(@D)
	$(CC_GCC) $(PB_STD) $(DURCI) $(PB_INC) -c $< -o $@
$(call PB_O,test): $(PB_C) $(PB_DOSSIER)/caster_admin.pb-c.h
	@mkdir -p $(@D)
	$(CC_GCC) $(PB_STD) -O1 -g -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE $(PB_INC) -c $< -o $@
$(call PB_O,asan): $(PB_C) $(PB_DOSSIER)/caster_admin.pb-c.h
	@mkdir -p $(@D)
	$(CC_CLANG) $(PB_STD) -O1 -g $(SAN) -fstack-protector-strong -fPIE $(PB_INC) -c $< -o $@
$(call PB_O,fuzz): $(PB_C) $(PB_DOSSIER)/caster_admin.pb-c.h
	@mkdir -p $(@D)
	$(CC_CLANG) $(PB_STD) -O1 -g -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all $(PB_INC) \
		-c $< -o $@

$(NATS_LIB): outils/nats.sh
	sh outils/nats.sh $(B)/tiers

$(B)/caster-nats: $(NATS_PRINCIPAL) $(NATS_MODULES) $(ENTETES) $(NATS_LIB)
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(INC) $(NATS_INC) $(NATS_PRINCIPAL) $(NATS_MODULES) $(DURCI_LD) \
		$(NATS_LIBS) -o $@

$(B)/caster-reprise: $(REPRISE_PRINCIPAL) $(REPRISE_MODULES) $(MODULES) $(ENTETES) $(call PB_O,prod) \
		$(call WAMR_LIB,prod)
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(INC) $(REPRISE_PRINCIPAL) $(REPRISE_MODULES) $(MODULES) $(call PB_O,prod) $(call WAMR_LIB,prod) $(DURCI_LD) \
		$(LIBS) -o $@

# Variantes : test (gcc-14, pour les essais et valgrind) et asan (clang-18, ASan + UBSan).
define VARIANTE
$(B)/$(1)/caster: $(PRINCIPAL) $(MODULES) $(ENTETES) $(call PB_O,$(1)) $(4)
	@mkdir -p $$(@D)
	$(2) $(NORMES) $(AVERT) $(3) $(INC) $(PRINCIPAL) $(MODULES) $(call PB_O,$(1)) $(4) $(LIBS) -o $$@
$(B)/$(1)/test_%: tests/test_%.c $(HARNAIS) $(MODULES) $(ENTETES) $(call PB_O,$(1)) $(4)
	@mkdir -p $$(@D)
	$(2) $(NORMES) $(AVERT) $(3) $(INC) $$< $(HARNAIS) $(MODULES) $(call PB_O,$(1)) $(4) $(LIBS) -o $$@
$(B)/$(1)/test_charge: tests/test_charge.c tests/charge_outils.c $(HARNAIS) $(MODULES) $(ENTETES) $(call PB_O,$(1)) $(4)
	@mkdir -p $$(@D)
	$(2) $(NORMES) $(AVERT) $(3) $(INC) $$< tests/charge_outils.c $(HARNAIS) $(MODULES) $(call PB_O,$(1)) $(4) $(LIBS) -o $$@
$(B)/$(1)/test_relais: tests/test_relais.c $(HARNAIS) src/nats/relais.c $(MODULES) $(ENTETES) $(call PB_O,$(1)) $(4)
	@mkdir -p $$(@D)
	$(2) $(NORMES) $(AVERT) $(3) $(INC) $$< $(HARNAIS) src/nats/relais.c $(MODULES) $(call PB_O,$(1)) $(4) $(LIBS) -o $$@
$(B)/$(1)/caster-nats: $(NATS_PRINCIPAL) $(NATS_MODULES) $(ENTETES) $(NATS_LIB)
	@mkdir -p $$(@D)
	$(2) $(NORMES) $(AVERT) $(3) $(INC) $(NATS_INC) $(NATS_PRINCIPAL) $(NATS_MODULES) $(NATS_LIBS) -o $$@
$(B)/$(1)/caster-reprise: $(REPRISE_PRINCIPAL) $(REPRISE_MODULES) $(MODULES) $(ENTETES) $(call PB_O,$(1)) $(4)
	@mkdir -p $$(@D)
	$(2) $(NORMES) $(AVERT) $(3) $(INC) $(REPRISE_PRINCIPAL) $(REPRISE_MODULES) $(MODULES) $(call PB_O,$(1)) $(4) $(LIBS) -o $$@
$(B)/$(1)/test_reprise: tests/test_reprise.c $(HARNAIS) $(REPRISE_MODULES) $(MODULES) $(ENTETES) $(call PB_O,$(1)) $(4)
	@mkdir -p $$(@D)
	$(2) $(NORMES) $(AVERT) $(3) $(INC) $$< $(HARNAIS) $(REPRISE_MODULES) $(MODULES) $(call PB_O,$(1)) $(4) $(LIBS) -o $$@
endef
# CASTER_ESSAIS : réglages réservés aux essais (clé essai_events_totals_period) ; jamais dans
# build/caster, le binaire de production.
# Bibliothèque WAMR : celle de prod sous test (mêmes compilateur et options, durcis), la variante
# asan sous asan (moteur instrumenté lui aussi).
$(eval $(call VARIANTE,test,$(CC_GCC),-O1 -g -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -DCASTER_ESSAIS,$(call WAMR_LIB,prod)))
$(eval $(call VARIANTE,asan,$(CC_CLANG),-O1 -g $(SAN) -DCASTER_ESSAIS,$(call WAMR_LIB,asan)))

# Moteur WebAssembly (voir WAMR_* plus haut). outils/wamr.sh ne refait rien si la source et les
# options n'ont pas changé (make -B, celui de l'analyse, ne coûte donc rien ; Makefile en dépendance :
# options changées ici, bibliothèque refaite).
$(call WAMR_LIB,prod): outils/wamr.sh outils/wamr-compteur.patch banc/wasm/sources.sh Makefile
	sh outils/wamr.sh $(WAMR)/sources prod $(CC_WAMR) "$(DURCI)"
# Sous asan et fuzz, le moteur garde ASan et UBSan, avec deux retraits : le contrôle d'alignement
# (l'interprète « rapide » écrit exprès des adresses non alignées dans son code préparé,
# wasm_loader.c ; admis par x86-64 et ARMv8), et la pile factice d'ASan (use-after-return) : le
# moteur mesure sa pile native par l'adresse de ses variables locales, qu'ASan mettrait ailleurs
# (« native stack overflow » à chaque appel). Notre code garde tous les contrôles.
$(call WAMR_LIB,asan): outils/wamr.sh outils/wamr-compteur.patch banc/wasm/sources.sh Makefile
	sh outils/wamr.sh $(WAMR)/sources asan $(CC_CLANG) "-O1 -g $(SAN) -fno-sanitize=alignment \
		-fsanitize-address-use-after-return=never -fstack-protector-strong"
$(call WAMR_LIB,fuzz): outils/wamr.sh outils/wamr-compteur.patch banc/wasm/sources.sh Makefile
	sh outils/wamr.sh $(WAMR)/sources fuzz $(CC_CLANG) "-O1 -g -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize=alignment \
		-fsanitize-address-use-after-return=never -fno-sanitize-recover=all"

# Modules WebAssembly des essais (voir WASM_CC plus haut) : import.wasm seulement laisse sa
# fonction non définie devenir un import (env.ouvrir), que le caster doit refuser.
$(B)/wasm/%.wasm: tests/wasm/%.c tests/wasm/module.h
	@mkdir -p $(@D)
	$(WASM_CC) $(if $(filter import,$*),$(IMPORTS_LIBRES)) $< -o $@

$(B)/fuzz/fuzz_%: fuzz/fuzz_%.c $(MODULES) $(ENTETES) $(call PB_O,fuzz) $(call WAMR_LIB,fuzz)
	@mkdir -p $(@D)
	$(CC_CLANG) $(NORMES) $(AVERT) -O1 -g -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(INC) $< $(MODULES) $(call PB_O,fuzz) $(call WAMR_LIB,fuzz) $(LIBS) -o $@
$(B)/fuzz/fuzz_reprise: fuzz/fuzz_reprise.c $(REPRISE_MODULES) $(MODULES) $(ENTETES) $(call PB_O,fuzz) $(call WAMR_LIB,fuzz)
	@mkdir -p $(@D)
	$(CC_CLANG) $(NORMES) $(AVERT) -O1 -g -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(INC) $< $(REPRISE_MODULES) $(MODULES) $(call PB_O,fuzz) $(call WAMR_LIB,fuzz) $(LIBS) -o $@
$(B)/fuzz/fuzz_relais: fuzz/fuzz_relais.c src/nats/relais.c $(MODULES) $(ENTETES) $(call PB_O,fuzz) $(call WAMR_LIB,fuzz)
	@mkdir -p $(@D)
	$(CC_CLANG) $(NORMES) $(AVERT) -O1 -g -fsanitize=fuzzer,address,undefined \
		-fno-sanitize-recover=all $(INC) $< src/nats/relais.c $(MODULES) $(call PB_O,fuzz) $(call WAMR_LIB,fuzz) $(LIBS) -o $@

# Chaque .c compilé seul par gcc-14 puis clang-18 : le moindre message fait échouer. Puis les
# règles d'écriture d'AGENTS.md vérifiées sur les sources.
normes: $(NATS_LIB) $(call WAMR_LIB,prod)
	@echec=0; n=0; \
	for f in $(TOUS_C); do \
	  for cc in $(CC_GCC) $(CC_CLANG); do \
	    n=$$((n + 1)); \
	    sortie=$$($$cc $(NORMES) $(AVERT) $(DURCI) $(INC) $(NATS_INC) -c "$$f" -o /dev/null 2>&1); code=$$?; \
	    if [ $$code -ne 0 ] || [ -n "$$sortie" ]; then echo "== $$cc $$f"; echo "$$sortie"; echec=1; fi; \
	  done; \
	  if grep -q CASTER_ESSAIS "$$f"; then for cc in $(CC_GCC) $(CC_CLANG); do \
	    n=$$((n + 1)); \
	    sortie=$$($$cc $(NORMES) $(AVERT) $(DURCI) -DCASTER_ESSAIS $(INC) $(NATS_INC) -c "$$f" -o /dev/null 2>&1); code=$$?; \
	    if [ $$code -ne 0 ] || [ -n "$$sortie" ]; then echo "== $$cc -DCASTER_ESSAIS $$f"; echo "$$sortie"; echec=1; fi; \
	  done; fi; \
	  if [ "$$(awk '/^#/ { print; exit }' "$$f")" != "#define _POSIX_C_SOURCE 200809L" ]; then \
	    echo "== $$f : la première directive doit être #define _POSIX_C_SOURCE 200809L"; echec=1; fi; \
	done; \
	for f in $(TOUS_C) $(ENTETES) tests/binaire.sh tests/sources_paralleles.sh tests/service.py tests/evenements.py tests/metriques.py tests/virtuels.py tests/amont.py tests/admin_pb.py tests/caster_nats.py tests/charge.py tests/charge_ntrip.py tests/boucle.py tests/rafale.py tests/msm_pyrtcm.py tests/reprise.py tests/wasm.py $(wildcard tests/preuves/*.py tests/preuves/*.md) $(wildcard tests/wasm/*.[ch]) tests/image.sh Dockerfile .dockerignore outils/analyse.sh outils/afl.sh outils/nats.sh outils/wamr.sh outils/afl/stdckdint.h outils/clang-tidy.yaml outils/analyse-attendu.txt outils/analyse-versions.txt outils/nodiscard.awk proto/caster_admin.proto outils/mutations-shacrypt.py outils/mutations-memoire.py outils/mutations-acces.py outils/mutations-xcrypt.py banc/banc.py banc/sondes/tout.sh Makefile \
	         $(wildcard banc/wasm/*.sh banc/wasm/*.py banc/wasm/Makefile banc/wasm/hote/*.[ch] banc/wasm/modules/*.[ch]); do \
	  if ! head -n 3 "$$f" | grep -q 'SPDX-License-Identifier: AGPL-3.0-or-later'; then \
	    echo "== $$f : en-tête SPDX AGPL-3.0-or-later absent"; echec=1; fi; \
	done; \
	if ! awk -f outils/nodiscard.awk $(TOUS_C) $(ENTETES); then \
	  echo "== fonction qui rend une valeur sans [[nodiscard]] (AGENTS.md § 2)"; echec=1; fi; \
	if grep -nE '_GNU_SOURCE|\bconstexpr\b|#[[:space:]]*embed|memset_explicit|\b0[bB][01]' \
	     $(TOUS_C) $(ENTETES); then \
	  echo "== construction interdite (AGENTS.md § 2)"; echec=1; fi; \
	if [ $$echec -ne 0 ]; then echo "normes : ÉCHEC"; exit 1; fi; \
	echo "normes : $$n compilations ($(words $(TOUS_C)) fichiers x 2 compilateurs), 0 message"

test: $(ESSAIS:%=$(B)/test/%) $(WASM_ESSAIS) $(B)/test/caster $(B)/test/caster-nats $(B)/test/caster-reprise $(B)/caster $(B)/test/resolveur.so $(B)/test/minuterie.so
	@set -e; if grep -q essai_events_totals_period $(B)/caster; then \
	  echo "== clé réservée aux essais présente dans $(B)/caster"; exit 1; fi; \
	echo "== pile non exécutable"; for b in $(B)/caster $(B)/test/caster; do \
	  readelf -lW $$b | awk '/GNU_STACK/ { t = 1; if ($$7 ~ /E/) e = 1 } END { exit !(t && !e) }' || \
	    { echo "== $$b : pile exécutable, ou en-tête GNU_STACK absent (WAMR : wasm-moteur.md § 5)"; exit 1; }; \
	done; \
	for e in $(ESSAIS); do echo "== $$e"; CASTER_WASM_DOSSIER=$(B)/wasm ./$(B)/test/$$e; done; \
	echo "== binaire"; tests/binaire.sh $(B)/test/caster; \
	echo "== sources parallèles"; tests/sources_paralleles.sh; \
	echo "== service"; CASTER_ESSAI_PORT=$(PORT_TEST) python3 -I tests/service.py $(B)/test/caster; \
	echo "== événements"; CASTER_ESSAI_PORT=$(PORT_TEST) python3 -I tests/evenements.py $(B)/test/caster; \
	echo "== métriques"; CASTER_ESSAI_PORT=$(PORT_TEST) python3 -I tests/metriques.py $(B)/test/caster; \
	echo "== virtuels"; CASTER_ESSAI_PORT=$(PORT_TEST) python3 -I tests/virtuels.py $(B)/test/caster; \
	echo "== relais amont"; CASTER_ESSAI_PORT=$(PORT_TEST) python3 -I tests/amont.py $(B)/test/caster; \
	echo "== admin-pb"; CASTER_ESSAI_PORT=$(PORT_TEST) CASTER_WASM_DOSSIER=$(B)/wasm python3 -I tests/admin_pb.py $(B)/test/caster; \
	echo "== wasm"; CASTER_ESSAI_PORT=$(PORT_TEST) CASTER_WASM_DOSSIER=$(B)/wasm python3 -I tests/wasm.py $(B)/test/caster; \
	echo "== caster-nats"; CASTER_ESSAI_PORT=$(PORT_TEST) python3 -I tests/caster_nats.py $(B)/test/caster-nats $(B)/test/caster; \
	echo "== caster-reprise"; CASTER_ESSAI_PORT=$(PORT_TEST) python3 -I tests/reprise.py $(B)/test/caster-reprise $(B)/test/caster

asan: $(ESSAIS:%=$(B)/asan/%) $(WASM_ESSAIS) $(B)/asan/caster $(B)/asan/caster-nats $(B)/asan/caster-reprise $(B)/test/resolveur.so $(B)/test/minuterie.so
	@set -e; for e in $(ESSAIS); do echo "== $$e (ASan+UBSan)"; CASTER_WASM_DOSSIER=$(B)/wasm $(ASAN_ENV) ./$(B)/asan/$$e; done; \
	echo "== binaire (ASan+UBSan)"; $(ASAN_ENV) tests/binaire.sh $(B)/asan/caster; \
	echo "== service (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) $(ASAN_ENV) python3 -I tests/service.py $(B)/asan/caster; \
	echo "== événements (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) $(ASAN_ENV) python3 -I tests/evenements.py $(B)/asan/caster; \
	echo "== métriques (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) $(ASAN_ENV) python3 -I tests/metriques.py $(B)/asan/caster; \
	echo "== virtuels (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) $(ASAN_ENV) python3 -I tests/virtuels.py $(B)/asan/caster; \
	echo "== relais amont (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) $(ASAN_ENV) python3 -I tests/amont.py $(B)/asan/caster; \
	echo "== admin-pb (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) CASTER_WASM_DOSSIER=$(B)/wasm $(ASAN_ENV) python3 -I tests/admin_pb.py $(B)/asan/caster; \
	echo "== wasm (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) CASTER_WASM_DOSSIER=$(B)/wasm $(ASAN_ENV) python3 -I tests/wasm.py $(B)/asan/caster; \
	echo "== caster-nats (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) $(ASAN_ENV) python3 -I tests/caster_nats.py $(B)/asan/caster-nats $(B)/asan/caster; \
	echo "== caster-reprise (ASan+UBSan)"; CASTER_ESSAI_PORT=$(PORT_ASAN) $(ASAN_ENV) python3 -I tests/reprise.py $(B)/asan/caster-reprise $(B)/asan/caster

valgrind: $(ESSAIS:%=$(B)/test/%) $(WASM_ESSAIS) $(B)/test/caster $(B)/test/caster-nats $(B)/test/caster-reprise $(B)/test/resolveur.so $(B)/test/minuterie.so
	@set -e; for e in $(ESSAIS); do echo "== $$e (valgrind)"; CASTER_WASM_DOSSIER=$(B)/wasm $(VALGRIND_ESSAIS) ./$(B)/test/$$e; done; \
	echo "== binaire (valgrind)"; tests/binaire.sh $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== service (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) python3 -I tests/service.py $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== événements (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) python3 -I tests/evenements.py $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== métriques (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) python3 -I tests/metriques.py $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== virtuels (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) python3 -I tests/virtuels.py $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== relais amont (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) python3 -I tests/amont.py $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== admin-pb (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) CASTER_WASM_DOSSIER=$(B)/wasm python3 -I tests/admin_pb.py $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== wasm (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) CASTER_WASM_DOSSIER=$(B)/wasm python3 -I tests/wasm.py $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== caster-nats (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) python3 -I tests/caster_nats.py $(B)/test/caster-nats $(B)/test/caster $(VALGRIND_BINAIRE); \
	echo "== caster-reprise (valgrind)"; CASTER_ESSAI_PORT=$(PORT_VALGRIND) python3 -I tests/reprise.py $(B)/test/caster-reprise $(B)/test/caster $(VALGRIND_BINAIRE)

# Preuves en boîte noire de TLS, proxy amont, synchronisation, GELF, conversion RTCM, quotas et
# IPv6 : critères et seuils gelés dans tests/preuves/CRITERES.md. `preuves` : vert attendu sur la
# variante test ; `preuves-asan` et `preuves-valgrind` : de même sous ASan + UBSan et sous valgrind ; `preuves-rouge` : chaque défaut
# provoqué de la liste (une ligne changée dans une copie, jamais dans le dépôt) doit faire échouer
# sa preuve sur le critère nommé. Ports 127.0.0.1 et ::1 : CASTER_PREUVES_PORT à + 9. Sans IPv6
# sur la machine, la preuve IPv6 sort avec 77 (« NON JOUÉ ») : admis en local, échec en CI.
CASTER_PREUVES_PORT ?= 24500
PREUVES := tls proxy synchro gelf rtcm quotas ipv6
PREUVES_OPTIONS := -O1 -g -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -DCASTER_ESSAIS
define JOUER_PREUVES
	@echec=0; for p in $(PREUVES); do echo "== preuve $$p$(2)"; \
	  CASTER_PREUVES_PORT=$(CASTER_PREUVES_PORT) $(3) python3 -I tests/preuves/$$p.py $(1); code=$$?; \
	  if [ $$code -eq 77 ] && [ -z "$$CI" ]; then echo "preuve $$p : NON JOUÉE sur cette machine (admis hors CI)"; \
	  elif [ $$code -ne 0 ]; then echec=1; fi; \
	done; \
	if [ $$echec -ne 0 ]; then echo "preuves$(2) : ÉCHEC"; exit 1; fi; echo "preuves$(2) : vert"
endef
preuves: $(B)/test/caster
	$(call JOUER_PREUVES,$(B)/test/caster,,)
preuves-asan: $(B)/asan/caster
	$(call JOUER_PREUVES,$(B)/asan/caster, (ASan+UBSan),$(ASAN_ENV))
preuves-valgrind: $(B)/test/caster
	$(call JOUER_PREUVES,$(B)/test/caster $(VALGRIND_BINAIRE), (valgrind),)
preuves-rouge: $(call PB_O,test) $(call WAMR_LIB,prod)
	python3 -I tests/preuves/rouge.py --cc "$(CC_GCC)" --cflags "$(NORMES) $(AVERT) $(PREUVES_OPTIONS) $(INC)" \
	  --modules "$(PRINCIPAL) $(MODULES)" --objets "$(call PB_O,test) $(call WAMR_LIB,prod)" --libs "$(LIBS)" \
	  --sortie $(B)/preuves --port $(CASTER_PREUVES_PORT) $(DEFAUTS)

# Résolveur de noms d'essai (tests/resolveur.c), chargé devant la libc par l'instance « vbs-noms »
# de tests/service.py et « métriques-vbs » de tests/metriques.py (sous test, asan et valgrind).
$(B)/test/resolveur.so: tests/resolveur.c
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) -O1 -g -fPIC -shared $< -o $@

# Armement de minuterie qui échoue à la demande (tests/minuterie.c), chargé par la seule instance
# « vbs-minuterie » de tests/service.py.
$(B)/test/minuterie.so: tests/minuterie.c
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) -O1 -g -fPIC -shared $< -o $@

# Corpus dans build/ (hors Git) ; graines : tests/donnees/, fuzz/graines/ (cas trouvés en
# relecture) et les modules WebAssembly d'essai ($(B)/wasm). FUZZ_SECONDS par cible. Dictionnaire : fuzz/NOM.dict s'il existe (NOM sans
# « fuzz_ »), sinon fuzz/yaml.dict.
fuzz: $(CIBLES_FUZZ:%=$(B)/fuzz/%) $(WASM_ESSAIS)
	@set -e; for c in $(CIBLES_FUZZ); do \
	  echo "== $$c ($(FUZZ_SECONDS) s)"; mkdir -p $(B)/corpus/$$c $(B)/fuzz/artefacts; \
	  dico=fuzz/$$(echo $$c | sed 's/^fuzz_//').dict; [ -f "$$dico" ] || dico=fuzz/yaml.dict; \
	  CASTER_WASM_DOSSIER=$(B)/wasm ./$(B)/fuzz/$$c -max_total_time=$(FUZZ_SECONDS) -max_len=16384 -timeout=10 \
	    -dict=$$dico -artifact_prefix=$(B)/fuzz/artefacts/$$c- -print_final_stats=1 \
	    $(B)/corpus/$$c tests/donnees fuzz/graines $(B)/wasm; \
	done

# Banc de comparaison boîte noire (banc/README.md). Avec REF=chemin : le binaire du caster de
# référence joue lui-même. Sans REF : ce caster est comparé aux transcriptions enregistrées de la
# référence (banc/oracle/), sans son binaire. B_BANC= le caster comparé ; par défaut REF
# lui-même (calibrage, 0 écart attendu), ou build/caster sans REF. Ports 127.0.0.1:24100-24104.
# SCENARIOS : motif (défaut : tous). ECARTS=1 : écarts voulus et nommés de
# banc/ecarts-voulus.txt appliqués des deux côtés (sinon : brut).
REF ?=
B_BANC ?= $(if $(REF),$(REF),$(B)/caster)
SCENARIOS ?= *
ORACLE_BANC := banc/oracle/$(if $(ECARTS),ecarts,brut)
banc: $(if $(filter $(B)/caster,$(B_BANC)),$(B)/caster)
	@if [ -n "$(REF)" ] && [ ! -x "$(REF)" ]; then \
	  echo "banc : $(REF) n'est pas un binaire (banc/README.md)"; exit 2; fi
	python3 -I banc/banc.py $(if $(REF),--a "$(REF)",--oracle $(ORACLE_BANC)) --b "$(B_BANC)" \
	  --scenarios '$(SCENARIOS)' --sortie $(B)/banc \
	  $(if $(ECARTS),--ecarts-voulus banc/ecarts-voulus.txt)

# Enregistre les transcriptions de la référence (un agent seulement : il faut son binaire). À
# refaire quand un scénario, banc/normalisation.txt ou banc/ecarts-voulus.txt change.
banc-oracle:
	@if [ -z "$(REF)" ] || [ ! -x "$(REF)" ]; then \
	  echo "banc-oracle : donner le binaire de référence : make banc-oracle REF=/chemin/caster"; exit 2; fi
	rm -rf $(B)/banc-oracle
	python3 -I banc/banc.py --a "$(REF)" --enregistrer $(B)/banc-oracle/brut --sortie $(B)/banc-oracle/travail
	python3 -I banc/banc.py --a "$(REF)" --enregistrer $(B)/banc-oracle/ecarts --sortie $(B)/banc-oracle/travail \
	  --ecarts-voulus banc/ecarts-voulus.txt
	@# Rien n'est remplacé si la référence n'a pas démarré partout, ou s'il manque un scénario.
	@for d in brut ecarts; do for s in banc/scenarios/*.scn; do \
	  f=$(B)/banc-oracle/$$d/$$(basename $$s .scn).txt; \
	  if [ "$$(head -n 1 "$$f" 2>/dev/null)" != "démarrage : prêt" ]; then \
	    echo "banc-oracle : $$f absent, ou la référence n'a pas démarré ; banc/oracle/ n'est pas modifié"; exit 1; fi; \
	done; done
	rm -rf banc/oracle/brut banc/oracle/ecarts
	mv $(B)/banc-oracle/brut $(B)/banc-oracle/ecarts banc/oracle/

# Scénarios qui doivent être identiques à la référence à l'étape en cours (docs/conception.md
# § 5) : joués en CI contre banc/oracle/ecarts (banc-reference) et contre banc/gel/
# (banc-attendus). Chaque étape y ajoute les siens ; on n'en retire jamais un pour passer au vert
# (AGENTS.md § 3).
BANC_ATTENDUS := 01 02 03 04 05 06 07 08 09 10 11 12
banc-reference: $(B)/caster
	@echec=0; for n in $(BANC_ATTENDUS); do \
	  python3 -I banc/banc.py --oracle banc/oracle/ecarts --b $(B)/caster --scenarios "$$n-*" \
	    --sortie $(B)/banc-reference --ecarts-voulus banc/ecarts-voulus.txt || echec=1; \
	done; \
	if [ $$echec -ne 0 ]; then \
	  echo "banc-reference : ÉCHEC (écart avec la référence enregistrée, ou banc en erreur : voir plus haut)"; \
	  cat $(B)/banc-reference/*.diff 2>/dev/null | head -n 200; exit 1; fi; \
	echo "banc-reference : $(words $(BANC_ATTENDUS)) scénarios identiques à la référence enregistrée"

# Banc figé (banc/gel/LISEZMOI.md) : ce caster contre ses propres transcriptions, enregistrées
# par make banc-gel et versionnées. Tout écart est un changement de comportement : voulu, on
# refait le gel dans la même PR et le diff de banc/gel/ le montre ; sinon, c'est une régression.
# Un scénario sans transcription figée est un échec, jamais un scénario sauté.
banc-attendus: $(B)/caster
	@echec=0; for n in $(BANC_ATTENDUS); do \
	  set -- banc/gel/$$n-*.txt; \
	  if [ ! -f "$$1" ]; then echo "banc-attendus : scénario $$n sans transcription figée dans banc/gel/"; echec=1; continue; fi; \
	  python3 -I banc/banc.py --oracle banc/gel --b $(B)/caster --scenarios "$$n-*" \
	    --sortie $(B)/banc-attendus --ecarts-voulus banc/gel/regles.txt || echec=1; \
	done; \
	if [ $$echec -ne 0 ]; then \
	  echo "banc-attendus : ÉCHEC (écart avec les transcriptions figées, ou banc en erreur : voir plus haut)"; \
	  cat $(B)/banc-attendus/*.diff 2>/dev/null | head -n 200; exit 1; fi; \
	echo "banc-attendus : $(words $(BANC_ATTENDUS)) scénarios identiques aux transcriptions figées (banc/gel/)"

# Refait banc/gel/ avec build/caster : deux enregistrements de suite, qui doivent être
# identiques ; rien n'est remplacé si le caster n'a pas démarré dans chaque scénario, s'il manque
# un scénario, ou si les deux enregistrements diffèrent (scénario qui dépend de l'instant).
banc-gel: $(B)/caster
	rm -rf $(B)/banc-gel
	@for i in 1 2; do \
	  python3 -I banc/banc.py --a $(B)/caster --enregistrer $(B)/banc-gel/$$i --sortie $(B)/banc-gel/travail$$i \
	    --ecarts-voulus banc/gel/regles.txt || exit 1; \
	  for s in banc/scenarios/*.scn; do \
	    f=$(B)/banc-gel/$$i/$$(basename $$s .scn).txt; \
	    if [ "$$(head -n 1 "$$f" 2>/dev/null)" != "démarrage : prêt" ]; then \
	      echo "banc-gel : $$f absent, ou le caster n'a pas démarré ; banc/gel/ n'est pas modifié"; exit 1; fi; \
	  done; \
	done; \
	if ! diff -r $(B)/banc-gel/1 $(B)/banc-gel/2 > $(B)/banc-gel/instabilite.diff; then \
	  echo "banc-gel : les deux enregistrements diffèrent ($(B)/banc-gel/instabilite.diff) ; banc/gel/ n'est pas modifié"; \
	  exit 1; fi
	rm -f banc/gel/[0-9][0-9]-*.txt
	cp $(B)/banc-gel/1/*.txt banc/gel/
	@echo "banc-gel : $$(ls $(B)/banc-gel/1/*.txt | wc -l) transcriptions figées dans banc/gel/"

# Analyse statique : gcc -fanalyzer, scan-build, clang-tidy, cppcheck, fonctions non employées
# (nm, readelf), flawfinder, semgrep (p/c,
# réseau ; SEMGREP=0 pour le sauter), shellcheck, ruff. Échoue sur un relevé absent de
# outils/analyse-attendu.txt ou disparu, et sur un outil absent ou en échec (chaque outil peut
# être sauté exprès : voir outils/analyse.sh). Sorties dans build/analyse.
analyse: $(NATS_LIB) $(call WAMR_LIB,prod)
	sh outils/analyse.sh

# AFL++ sur requête, chunked et comptes (AFL_SECONDES par cible, 1500 par défaut).
afl:
	sh outils/afl.sh

# Mesure de charge du choix de base (hors CI) : 1 000 bases, 10 000 rovers simulés
# (tests/charge_near.c ; résultat écrit dans docs/contrats/ntrip.md § 2.3).
charge-near: tests/charge_near.c src/near/near.c src/commun/gga.c $(ENTETES)
	@mkdir -p $(B)
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(INC) tests/charge_near.c src/near/near.c src/commun/gga.c -lm \
		-o $(B)/charge-near
	./$(B)/charge-near

# Refait les fichiers générés de l'API Protobuf (à versionner ensuite). Demande protoc-c 1.4.1
# (paquet protobuf-c-compiler) : la version est vérifiée, pour que les fichiers versionnés
# disent vrai sur ce qui les a produits (THIRD_PARTY.md).
protobuf:
	@v=$$(protoc-c --version 2>/dev/null | head -n 1); if [ "$$v" != "$(PROTOC_C_VERSION)" ]; then \
	  echo "protobuf : $(PROTOC_C_VERSION) attendu (protoc-c --version : $$v)"; exit 1; fi
	protoc-c --c_out=$(PB_DOSSIER) --proto_path=proto $(PB_PROTO)

# Banc de choix du moteur WebAssembly (hors CI : télécharge WAMR et wasm3 dans build/banc-wasm,
# versions et empreintes figées ; environ 2 min). Résultat : build/banc-wasm/mesures.txt.
banc-wasm:
	$(MAKE) -C banc/wasm B=$(abspath $(B))/banc-wasm CC_GCC=$(CC_GCC) CC_CLANG=$(CC_CLANG)

# Générateur de charge NTRIP (docs/banc-charge.md ; étape 10). Binaire à part, durci comme le
# caster, lié à libevent seulement.
$(B)/charge-ntrip: $(CHARGE_C) tests/charge_outils.h
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(INC) $(CHARGE_C) $(DURCI_LD) -levent_core -lm -o $@

# Image Docker du caster (Dockerfile, docs/image.md) : construite depuis ce dépôt seul, puis
# essayée (tests/image.sh : WAMR et nats.c vérifiés, contenu, durcissement, table des sources).
# Demande Docker et un accès à github.com (WAMR et nats.c téléchargés à la construction).
image:
	sh tests/image.sh

# Petit essai de charge, joué en CI : 20 sources, 200 rovers (NTRIP 1 et 2, NEAR, VBS), 20 s ;
# 0 perte, 0 erreur, latence p99 sous CHARGE_P99_MS (large : la CI partage sa machine). Ports
# CASTER_ESSAI_PORT + 30 et + 31 (hors des séries test, asan et valgrind).
PORT_CHARGE     := $(shell expr $(PORT_ESSAIS) + 30)
PORT_CHARGE_VBS := $(shell expr $(PORT_ESSAIS) + 31)
CHARGE_P99_MS ?= 250
charge-ci: $(B)/caster $(B)/charge-ntrip
	python3 -I tests/charge_ntrip.py --outil $(B)/charge-ntrip --caster $(B)/caster \
	  --port $(PORT_CHARGE) --vbs-port $(PORT_CHARGE_VBS) --sortie $(B)/charge-ci \
	  --sources 20 --rovers 200 --montee 5 --duree 15 --part-v1 0.3 --part-near 0.3 --part-vbs 0.1 \
	  --max-p99-ms $(CHARGE_P99_MS) --max-connexion-p99-ms 1000

# Mesure locale (hors CI) : le caster de ce dépôt (ou CASTER=…, même famille de configuration),
# lancé ici sur 127.0.0.1. SOURCES, ROVERS, MONTEE, DUREE réglables.
CASTER ?= $(B)/caster
SOURCES ?= 100
ROVERS ?= 1000
MONTEE ?= 20
DUREE ?= 60
charge-locale: $(B)/charge-ntrip $(if $(filter $(B)/caster,$(CASTER)),$(B)/caster)
	python3 -I tests/charge_ntrip.py --outil $(B)/charge-ntrip --caster $(CASTER) \
	  --port $(PORT_CHARGE) --vbs-port $(PORT_CHARGE_VBS) --sortie $(B)/charge-locale \
	  --sources $(SOURCES) --rovers $(ROVERS) --montee $(MONTEE) --duree $(DUREE) \
	  --part-v1 0.3 --part-near 0.3 --part-vbs 0.1

# Machine modeste SIMULÉE (hors CI ; docs/banc-charge.md § 7) : la même mesure, le caster plafonné
# par un groupe de contrôle du noyau à PI_CPU (part d'un cœur de CETTE machine) et PI_MEMOIRE_MIO.
# Ce n'est pas un Raspberry Pi : même processeur, mêmes instructions, seul le temps est rationné.
# Refusé (code 2) si le système ne laisse pas créer le groupe.
PI_CPU ?= 0.30
PI_MEMOIRE_MIO ?= 1024
charge-pi-simule: $(B)/charge-ntrip $(if $(filter $(B)/caster,$(CASTER)),$(B)/caster)
	python3 -I tests/charge_ntrip.py --outil $(B)/charge-ntrip --caster $(CASTER) \
	  --port $(PORT_CHARGE) --vbs-port $(PORT_CHARGE_VBS) --sortie $(B)/charge-pi-simule \
	  --sources $(SOURCES) --rovers $(ROVERS) --montee $(MONTEE) --duree $(DUREE) \
	  --part-v1 0.3 --part-near 0.3 --part-vbs 0.1 \
	  --limite-cpu $(PI_CPU) --limite-memoire-mio $(PI_MEMOIRE_MIO)

# Contre un caster déjà lancé (le caster actuel, par exemple) : désactivé tant que CIBLE=IP:PORT
# n'est pas donné ; jamais d'adresse par défaut. Une adresse qui n'est pas de bouclage demande en
# plus HORS_BOUCLE=1 et l'accord de l'exploitant de la machine (AGENTS.md § 4). Le caster cible
# doit avoir lu la configuration écrite par `charge-ntrip --ecrire-config` (docs/banc-charge.md).
CIBLE ?=
charge-actuel: $(B)/charge-ntrip
	@if [ -z "$(CIBLE)" ]; then \
	  echo "charge-actuel : désactivé ; donner CIBLE=IP:PORT (docs/banc-charge.md)"; exit 2; fi
	python3 -I tests/charge_ntrip.py --outil $(B)/charge-ntrip --cible "$(CIBLE)" \
	  $(if $(HORS_BOUCLE),--hors-boucle) $(if $(PID),--pid $(PID)) --sortie $(B)/charge-actuel \
	  --sources $(SOURCES) --rovers $(ROVERS) --montee $(MONTEE) --duree $(DUREE) \
	  --part-v1 0.3 --part-near 0.3 --part-vbs 0

# Schéma des réglages (docs/contrats/caster-yaml.md § Schéma des réglages) : récrit la copie
# versionnée depuis le binaire. make test échoue tant qu'elle diffère de `caster --schema`.
schema: $(B)/caster
	./$(B)/caster --schema > $(B)/caster-yaml.schema.json
	mv $(B)/caster-yaml.schema.json docs/contrats/caster-yaml.schema.json

clean:
	rm -rf $(B)
