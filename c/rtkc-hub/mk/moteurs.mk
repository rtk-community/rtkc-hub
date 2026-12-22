# SPDX-License-Identifier: AGPL-3.0-or-later
# Les tests de contrat et de lecture ne nécessitent ni service ni observations GNSS.
MOTEURS_SRC = src/moteurs.c src/moteurs_reglages.c src/moteurs_controle.c
MOTEURS_HDR = include/moteurs_controle.h include/moteurs.h include/vbs_plus_read.h src/compat.h src/mh_common.h
MOTEURS_ESSAIS = tests/vbs_plus_conflit.c tests/t_moteurs_controle.c tests/t_moteurs.c tests/t_vbs_plus_read.c fuzz/fz_vbs_plus_read.c
ALL_C += $(MOTEURS_ESSAIS)
.PHONY: moteurs-check moteurs-valgrind moteurs-fuzz
check: moteurs-check
valgrind: moteurs-valgrind
fuzz: moteurs-fuzz

$(B)/test-moteurs-san: tests/t_moteurs.c $(MOTEURS_SRC) $(MOTEURS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< $(MOTEURS_SRC) -ljansson -lm -o $@
$(B)/test-vbs-plus-read-san: tests/t_vbs_plus_read.c src/vbs_plus_read.c $(MOTEURS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< src/vbs_plus_read.c -ljansson -lm -o $@
moteurs-check: $(B)/test-moteurs-controle-san $(B)/test-moteurs-san $(B)/test-vbs-plus-read-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 $(B)/test-moteurs-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 $(B)/test-vbs-plus-read-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 $(B)/test-moteurs-controle-san
	node tests/vigie/moteurs.js
$(B)/test-moteurs-vg: tests/t_moteurs.c $(MOTEURS_SRC) $(MOTEURS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< $(MOTEURS_SRC) -ljansson -lm -o $@
$(B)/test-vbs-plus-read-vg: tests/t_vbs_plus_read.c src/vbs_plus_read.c $(MOTEURS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< src/vbs_plus_read.c -ljansson -lm -o $@
moteurs-valgrind: $(B)/test-moteurs-controle-vg $(B)/test-moteurs-vg $(B)/test-vbs-plus-read-vg
	$(VG) $(B)/test-moteurs-controle-vg
	$(VG) $(B)/test-moteurs-vg
	$(VG) $(B)/test-vbs-plus-read-vg
$(B)/fuzz-vbs-plus-read: fuzz/fz_vbs_plus_read.c src/vbs_plus_read.c $(MOTEURS_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) $(WARN) -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	  $< src/vbs_plus_read.c -ljansson -lm -o $@
moteurs-fuzz: $(B)/fuzz-vbs-plus-read
	mkdir -p $(B)/corpus-vbs-plus
	$(B)/fuzz-vbs-plus-read -max_total_time=$(FUZZ_SECONDS) -max_len=1048576 \
	  -artifact_prefix=$(B)/ $(B)/corpus-vbs-plus tests/vbs_plus/corpus
$(B)/test-moteurs-controle-san: tests/t_moteurs_controle.c src/moteurs_controle.c $(MOTEURS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) $< src/moteurs_controle.c -ljansson -lm -o $@
$(B)/test-moteurs-controle-vg: tests/t_moteurs_controle.c src/moteurs_controle.c $(MOTEURS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) $< src/moteurs_controle.c -ljansson -lm -o $@

# Hub instrumenté et navigateur local, sans accès extérieur. La comparaison
# complémentaire avec le binaire de main est demandée via VBS_PLUS_MAIN.
.PHONY: essai-vbs-plus
check: essai-vbs-plus
$(B)/vbs-plus-conflit: tests/vbs_plus_conflit.c src/moteurs_controle.c $(MOTEURS_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(OPT) $< src/moteurs_controle.c -ljansson -lm -o $@

essai-vbs-plus: $(B)/mh-backoffice-san $(B)/vbs-plus-conflit
	@set -eu; sortie=$$(mktemp -d "$(B)/vigie-vbs-plus.XXXXXX"); \
	  echo "Captures Vigie 2× dans $$sortie/captures"; \
	  tools/base_jetable.sh $(PYTHON) -IB tests/vbs_plus_e2e.py \
	    $(if $(VBS_PLUS_MAIN),--main "$(VBS_PLUS_MAIN)") --c $(B)/mh-backoffice-san \
	    --conflit $(B)/vbs-plus-conflit --captures "$$sortie/captures"
