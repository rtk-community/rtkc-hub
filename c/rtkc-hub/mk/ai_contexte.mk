# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Ce qui part chez le fournisseur d'IA (« Demander à l'assistant ») : protection du contexte et
# aperçu avant envoi (correctif RGPD par défaut, docs/hub-c/assistant-ia.md), propre au hub C.
# Inclus à la fin du Makefile : source ajoutée au hub, essai unitaire à check et valgrind, essai de
# bout en bout (API, faux fournisseur local, puis la page Agents IA dans Chromium, français et
# anglais) sur une base jetable.
AI_CONTEXTE_SRC = src/ai_contexte.c
HUB_SRC += src/ai_contexte.c
ALL_C += tests/test_ai_contexte.c
$(B)/mh-backoffice: $(B)/ai_contexte.o
$(B)/mh-backoffice-san: src/ai_contexte.c src/ai_contexte.h

$(B)/test-ai-contexte-san: tests/test_ai_contexte.c $(AI_CONTEXTE_SRC) src/ai_contexte.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ai_contexte.c $(AI_CONTEXTE_SRC) -ljansson -lm -o $@
$(B)/test-ai-contexte-vg: tests/test_ai_contexte.c $(AI_CONTEXTE_SRC) src/ai_contexte.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ai_contexte.c $(AI_CONTEXTE_SRC) -ljansson -lm -o $@

.PHONY: check-ai-contexte valgrind-ai-contexte essai-ia-apercu
check: check-ai-contexte essai-ia-apercu
check-ai-contexte: $(B)/test-ai-contexte-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ai-contexte-san
valgrind: valgrind-ai-contexte
valgrind-ai-contexte: $(B)/test-ai-contexte-vg
	$(VG) $(B)/test-ai-contexte-vg
# De bout en bout : le hub C (assainisseurs) sur une base jetable (127.0.0.1), un faux fournisseur
# d'IA local qui garde ce qu'il reçoit ; une base et des alertes pleines de données personnelles ;
# l'aperçu (POST /api/v1/ai/apercu) puis l'envoi (POST /api/v1/ai/ask) sont inspectés ; puis la page
# Agents IA dans Chromium (scripts/test-hub-vigie-ia-apercu.cjs), en français et en anglais.
essai-ia-apercu: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ia_apercu.py --c $(B)/mh-backoffice-san
# Fuzz : textes et arbres JSON quelconques (fuzz/fuzz_ai_contexte.c).
ALL_C += fuzz/fuzz_ai_contexte.c
FUZZ_TARGETS += fuzz_ai_contexte
$(B)/fuzz_ai_contexte: fuzz/fuzz_ai_contexte.c $(AI_CONTEXTE_SRC) src/ai_contexte.h | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(AI_CONTEXTE_SRC) -ljansson -lm -o $@
