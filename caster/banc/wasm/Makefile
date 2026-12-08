# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Banc de choix du moteur WebAssembly (docs/extensions/wasm-moteur.md). Rien de ceci n'entre
# dans le caster. Lancé depuis la racine du dépôt par `make banc-wasm`, ou ici par `make`.
#
# Cibles : mesures (défaut : construit tout, joue le banc de chaque moteur, écrit
# $(B)/mesures.txt), normes-moteurs (sources des moteurs compilées avec nos options C23
# -Werror : nombre de fichiers refusés), tailles (taille ajoutée au binaire), clean.
#
# Les sources des moteurs sont téléchargées dans $(B)/sources par sources.sh (version figée,
# commit et empreinte SHA-256 du contenu vérifiés), jamais versionnées.
#
# Moteurs et variantes :
#   wamr-rapide         WAMR 2.4.6, interprète « rapide » (fast interp), compteur d'instructions
#   wamr-classique      WAMR 2.4.6, interprète classique, compteur d'instructions
#   wamr-sans-compteur  WAMR 2.4.6, interprète rapide sans compteur (coût du compteur)
#   wasm3               wasm3 0.9.0 (plafond : appels de fonction, voir hote/moteur_wasm3.c)
#   natif               modules compilés en natif, sans moteur ni bac à sable (référence)

B        ?= ../../build/banc-wasm
SRC      := $(B)/sources
CC_GCC   ?= gcc-14
CC_CLANG ?= clang-18
APPELS   ?= 200000
MUTATIONS ?= 2000
# Passes du temps par appel (la première joue aussi le bac à sable et le fuzz) : stabilité des
# médianes.
PASSES   ?= 3

NORMES   := -std=c23 -Wall -Wextra -Wpedantic -Werror
AVERT    := -Wshadow -Wconversion -Wvla -Wformat=2 -Wmissing-prototypes -Wstrict-prototypes \
            -Wcast-qual -Wundef
DURCI    := -O2 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE
DURCI_LD := -pie -Wl,-z,relro,-z,now

# Modules : wasm32 sans libc, une page de 64 Kio au départ (pile de 8 Kio en tête), pas de
# plafond écrit dans le module (c'est l'hôte qui borne).
WASM_CC  := $(CC_CLANG) --target=wasm32 $(NORMES) -O2 -nostdlib -ffreestanding \
            -Wl,--no-entry -Wl,--stack-first -Wl,-z,stack-size=8192 -Wl,--initial-memory=65536
MODULES  := regle filtre hostile evasion
# evasion.wasm seulement : sa fonction non définie devient un import (env.ouvrir).
IMPORTS_LIBRES := -Wl,--allow-undefined
WASM     := $(MODULES:%=$(B)/modules/%.wasm)

# WAMR : interprète seulement (ni AOT ni JIT : pas de mémoire exécutable), sans WASI ni libc
# intégrée (aucun accès au disque ni au réseau), sans fils, sans modules multiples ; bornes
# vérifiées par logiciel (WAMR_DISABLE_HW_BOUND_CHECK : pas de réservation de 8 Gio par
# instance ni de gestionnaire de SIGSEGV dans le processus) ; lecteur complet (validation) ;
# appel des fonctions de l'hôte écrit en C (WAMR_BUILD_INVOKE_NATIVE_GENERAL) : le fichier
# assembleur x86-64 par défaut (invokeNative_em64.s) n'a pas de section .note.GNU-stack et rend
# la pile de TOUT le binaire exécutable (vérifié par la cible pile-non-executable) ; pas
# d'écriture du registre GS (WAMR_DISABLE_WRITE_GS_BASE) : sinon WAMR l'active si la machine de
# construction a l'instruction wrgsbase, écrit GS à chaque appel (utile à l'AOT seulement), et
# le binaire meurt (SIGILL) sur une machine ou sous un outil (valgrind) qui ne l'a pas.
WAMR_COMMUN := -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=$(CC_GCC) -DCMAKE_C_FLAGS="$(DURCI)" \
	-DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
	-DWAMR_BUILD_INTERP=1 -DWAMR_BUILD_AOT=0 -DWAMR_BUILD_JIT=0 -DWAMR_BUILD_FAST_JIT=0 \
	-DWAMR_BUILD_LIBC_BUILTIN=0 -DWAMR_BUILD_LIBC_WASI=0 -DWAMR_BUILD_SIMD=0 -DWAMR_BUILD_REF_TYPES=0 \
	-DWAMR_BUILD_MULTI_MODULE=0 -DWAMR_BUILD_THREAD_MGR=0 -DWAMR_BUILD_LIB_PTHREAD=0 \
	-DWAMR_BUILD_LIB_WASI_THREADS=0 -DWAMR_BUILD_SHARED_MEMORY=0 -DWAMR_BUILD_MINI_LOADER=0 \
	-DWAMR_BUILD_BULK_MEMORY=1 -DWAMR_DISABLE_HW_BOUND_CHECK=1 -DWAMR_BUILD_INVOKE_NATIVE_GENERAL=1 \
	-DWAMR_DISABLE_WRITE_GS_BASE=1
WAMR_INC := -isystem $(SRC)/wamr-src/core/iwasm/include

# wasm3 : le cœur seulement (sans WASI, libc, traceur) ; ses en-têtes internes sont lus par
# hote/moteur_wasm3.c (plafond de mémoire). Options de construction de wasm3 (C11).
WASM3_C  := m3_bind m3_code m3_compile m3_core m3_env m3_exec m3_function m3_info m3_module m3_parse m3_validate
WASM3_O  := $(WASM3_C:%=$(B)/wasm3/%.o)
WASM3_INC := -isystem $(SRC)/wasm3-src/source

VARIANTES ?= wamr-rapide wamr-classique wamr-sans-compteur wasm3 natif

.PHONY: FORCE mesures normes-moteurs normes-banc tailles clean sources pile-non-executable

mesures: normes-banc $(VARIANTES:%=$(B)/banc-%) $(WASM) tailles normes-moteurs pile-non-executable
	@echec=0; : > $(B)/mesures.txt; \
	uname -m -r >> $(B)/mesures.txt; grep -m1 'model name' /proc/cpuinfo >> $(B)/mesures.txt || true; \
	for v in $(VARIANTES); do \
	  $(B)/banc-$$v $(B)/modules --appels $(APPELS) --mutations $(MUTATIONS) > $(B)/sortie.txt; code=$$?; \
	  cat $(B)/sortie.txt | tee -a $(B)/mesures.txt; \
	  [ $$code -eq 0 ] || { echo "== banc-$$v : ÉCHEC (code $$code)" | tee -a $(B)/mesures.txt; echec=1; }; \
	done; \
	for p in $$(seq 2 $(PASSES)); do for v in $(VARIANTES); do \
	  echo "== passe $$p sur $(PASSES), temps seulement : $$v" | tee -a $(B)/mesures.txt; \
	  $(B)/banc-$$v $(B)/modules --appels $(APPELS) --bac-a-sable 0 > $(B)/sortie.txt; code=$$?; \
	  grep -E 'temps par appel|ÉCHEC' $(B)/sortie.txt | tee -a $(B)/mesures.txt; \
	  [ $$code -eq 0 ] || { echo "== banc-$$v : ÉCHEC (code $$code)" | tee -a $(B)/mesures.txt; echec=1; }; \
	done; done; \
	cat $(B)/tailles.txt $(B)/normes-moteurs.txt >> $(B)/mesures.txt; \
	echo "== mesures écrites dans $(B)/mesures.txt"; \
	[ $$echec -eq 0 ] || { echo "banc-wasm : ÉCHEC (défaut du bac à sable ou mesure impossible, voir plus haut)"; exit 1; }

sources: $(SRC)/wamr-src.verifie $(SRC)/wasm3-src.verifie

# Joué à chaque fois (FORCE) : sources.sh recalcule l'empreinte de la source déjà là, et ne
# réécrit le témoin (donc ne fait reconstruire le moteur) que s'il a dû la récupérer de nouveau.
$(SRC)/%-src.verifie: sources.sh FORCE
	@sh sources.sh $* $(SRC)

FORCE:

$(B)/modules/%.wasm: modules/%.c modules/module.h
	@mkdir -p $(@D)
	$(WASM_CC) $(if $(filter evasion,$*),$(IMPORTS_LIBRES)) $< -o $@

# ---- WAMR ----
define WAMR
$(B)/$(1)/libiwasm.a: $(SRC)/wamr-src.verifie
	@mkdir -p $(B)/$(1)
	cmake -S $(SRC)/wamr-src/product-mini/platforms/linux -B $(B)/$(1) $(WAMR_COMMUN) $(2) \
		> $(B)/$(1)/cmake.txt 2>&1 || { cat $(B)/$(1)/cmake.txt; exit 1; }
	cmake --build $(B)/$(1) --target vmlib -j 4 > $(B)/$(1)/construction.txt 2>&1 || \
		{ tail -40 $(B)/$(1)/construction.txt; exit 1; }
endef
$(eval $(call WAMR,wamr-rapide,-DWAMR_BUILD_FAST_INTERP=1 -DWAMR_BUILD_INSTRUCTION_METERING=1))
$(eval $(call WAMR,wamr-classique,-DWAMR_BUILD_FAST_INTERP=0 -DWAMR_BUILD_INSTRUCTION_METERING=1))
$(eval $(call WAMR,wamr-sans-compteur,-DWAMR_BUILD_FAST_INTERP=1 -DWAMR_BUILD_INSTRUCTION_METERING=0))

WAMR_DEF_wamr-rapide        := -DVARIANTE_WAMR='"wamr-rapide (WAMR 2.4.6, fast interp)"'
WAMR_DEF_wamr-classique     := -DVARIANTE_WAMR='"wamr-classique (WAMR 2.4.6, classic interp)"'
WAMR_DEF_wamr-sans-compteur := -DVARIANTE_WAMR='"wamr-sans-compteur (WAMR 2.4.6, fast interp, sans compteur)"' \
                               -DWAMR_SANS_COMPTEUR

$(B)/banc-wamr-%: hote/banc.c hote/moteur.h hote/moteur_wamr.c $(B)/wamr-%/libiwasm.a
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(WAMR_INC) $(WAMR_DEF_wamr-$*) hote/banc.c hote/moteur_wamr.c \
		$(B)/wamr-$*/libiwasm.a $(DURCI_LD) -lm -lpthread -o $@

$(B)/taille-wamr-%: hote/taille.c hote/moteur.h hote/moteur_wamr.c $(B)/wamr-%/libiwasm.a
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(WAMR_INC) $(WAMR_DEF_wamr-$*) hote/taille.c hote/moteur_wamr.c \
		$(B)/wamr-$*/libiwasm.a $(DURCI_LD) -Wl,--gc-sections -s -lm -lpthread -o $@

# ---- wasm3 ----
$(B)/wasm3/%.o: $(SRC)/wasm3-src.verifie
	@mkdir -p $(@D)
	$(CC_GCC) -std=gnu11 $(DURCI) -Dd_m3HasWASI=0 -c $(SRC)/wasm3-src/source/$*.c -o $@

$(B)/wasm3/libm3.a: $(WASM3_O)
	rm -f $@; ar rcs $@ $(WASM3_O)

# m3_env.h (interne) n'est pas écrit pour -Wpedantic -Wconversion : avertissements des en-têtes
# de wasm3 tus par -isystem, nos propres fichiers restent sous NORMES et AVERT.
$(B)/banc-wasm3: hote/banc.c hote/moteur.h hote/moteur_wasm3.c $(B)/wasm3/libm3.a
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(WASM3_INC) -DBORNE_APPELS=10000 hote/banc.c hote/moteur_wasm3.c \
		$(B)/wasm3/libm3.a $(DURCI_LD) -lm -o $@

$(B)/taille-wasm3: hote/taille.c hote/moteur.h hote/moteur_wasm3.c $(B)/wasm3/libm3.a
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) $(WASM3_INC) hote/taille.c hote/moteur_wasm3.c \
		$(B)/wasm3/libm3.a $(DURCI_LD) -Wl,--gc-sections -s -lm -o $@

# ---- référence native ----
$(B)/banc-natif: hote/banc.c hote/moteur.h hote/moteur_natif.c modules/regle.c modules/filtre.c modules/module.h
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) -DSANS_BAC_A_SABLE hote/banc.c hote/moteur_natif.c modules/regle.c \
		modules/filtre.c $(DURCI_LD) -o $@

$(B)/taille-natif: hote/taille.c hote/moteur.h hote/moteur_natif.c modules/regle.c modules/filtre.c
	@mkdir -p $(@D)
	$(CC_GCC) $(NORMES) $(AVERT) $(DURCI) hote/taille.c hote/moteur_natif.c modules/regle.c modules/filtre.c \
		$(DURCI_LD) -Wl,--gc-sections -s -o $@

TAILLES := natif wamr-rapide wamr-classique wasm3
tailles: $(TAILLES:%=$(B)/taille-%) $(B)/modules/regle.wasm
	@set -e; base=$$(stat -c %s $(B)/taille-natif); \
	echo "== taille ajoutée au binaire (gcc-14 -O2 durci, --gc-sections, strip ; écart avec la variante native)" \
	  > $(B)/tailles.txt; \
	for v in $(TAILLES); do \
	  $(B)/taille-$$v $(B)/modules/regle.wasm > /dev/null; \
	  t=$$(stat -c %s $(B)/taille-$$v); \
	  echo "taille-$$v : $$t octets, ajout $$(( (t - base) / 1024 )) Kio" >> $(B)/tailles.txt; \
	done; cat $(B)/tailles.txt

# Notre code du banc : chaque .c compilé par gcc-14 puis clang-18, NORMES, AVERT, durci, sans
# un seul message (comme `make normes` à la racine).
BANC_C := hote/banc.c hote/taille.c hote/moteur_natif.c modules/regle.c modules/filtre.c \
          modules/hostile.c modules/evasion.c
normes-banc: sources
	@set -e; n=0; for cc in $(CC_GCC) $(CC_CLANG); do \
	  for f in $(BANC_C) hote/moteur_wamr.c hote/moteur_wasm3.c; do \
	    s=$$($$cc $(NORMES) $(AVERT) $(DURCI) $(WAMR_INC) $(WASM3_INC) -c $$f -o /dev/null 2>&1) || \
	      { echo "== $$cc $$f"; echo "$$s"; exit 1; }; \
	    [ -z "$$s" ] || { echo "== $$cc $$f"; echo "$$s"; exit 1; }; n=$$((n + 1)); \
	  done; \
	done; echo "normes du banc : $$n compilations, 0 message"

# Sources des moteurs compilées une à une avec NOS options (C23, -Werror, AVERT, durci), par
# gcc-14 puis clang-18 : nombre de fichiers refusés. Montre si le moteur peut entrer dans
# `make normes` ou doit être isolé (options à lui, en-têtes en -isystem).
normes-moteurs: $(B)/wamr-rapide/libiwasm.a $(SRC)/wasm3-src.verifie
	@python3 -I normes_moteurs.py $(B)/wamr-rapide/compile_commands.json $(SRC)/wasm3-src/source \
	  "$(WASM3_C)" "$(CC_GCC) $(CC_CLANG)" "$(NORMES) $(AVERT) $(DURCI)" > $(B)/normes-moteurs.txt; \
	cat $(B)/normes-moteurs.txt

# Durcissement : aucun binaire du banc ne doit avoir une pile exécutable (PT_GNU_STACK RWE).
pile-non-executable: $(VARIANTES:%=$(B)/banc-%) $(TAILLES:%=$(B)/taille-%)
	@set -e; for f in $^; do \
	  if readelf -lW $$f | grep GNU_STACK | grep -q RWE; then \
	    echo "== $$f : pile exécutable"; exit 1; fi; \
	done; echo "pile non exécutable : $(words $^) binaires vérifiés"

clean:
	rm -rf $(B)
