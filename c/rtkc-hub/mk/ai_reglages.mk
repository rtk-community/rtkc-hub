# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Page « Assistant IA » (propre au hub C, docs/hub-c/assistant-ia.md) : fournisseurs et formats
# d'échange, adresse d'une IA du réseau, réglage et clé, routes. Inclus à la fin du Makefile : essais
# unitaires et fuzz des parties pures, essai de bout en bout avec de faux fournisseurs sur 127.0.0.1.
AI_FOURN_SRC = src/ai_fournisseurs.c src/ai.c src/serde.c src/chrono.c src/reports.c src/text.c src/json.c src/http.c src/buf.c \
               src/resp.c src/log.c src/auth.c src/b64.c
HUB_SRC += src/maj_adresse.c src/ai_fournisseurs.c src/ai_adresse.c src/ai_reglages.c src/routes_ai.c
ALL_C += tests/test_ai_fournisseurs.c tests/test_ai_adresse.c fuzz/fuzz_ai_fournisseurs.c fuzz/fuzz_ai_adresse.c
$(B)/mh-backoffice: $(B)/maj_adresse.o $(B)/ai_fournisseurs.o $(B)/ai_adresse.o $(B)/ai_reglages.o $(B)/routes_ai.o
AI_REGL_DEP = src/ai_fournisseurs.c src/ai_adresse.c src/ai_reglages.c src/routes_ai.c
$(B)/mh-backoffice-san: $(AI_REGL_DEP)

$(B)/test-ai-fournisseurs-san: tests/test_ai_fournisseurs.c $(AI_FOURN_SRC) src/ai_fournisseurs.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ai_fournisseurs.c $(AI_FOURN_SRC) -ljansson -largon2 -lcrypto -lm -o $@
$(B)/test-ai-fournisseurs-vg: tests/test_ai_fournisseurs.c $(AI_FOURN_SRC) src/ai_fournisseurs.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ai_fournisseurs.c $(AI_FOURN_SRC) -ljansson -largon2 -lcrypto -lm -o $@
# L'adresse, la clé et le client HTTP sont essayés dans le hub entier (sans main.c), comme test-clients-http.
$(B)/test-ai-adresse-san: tests/test_ai_adresse.c $(HUB_SANS_MAIN) $(HUB_HDR) $(GNSS_LIB_SAN) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ai_adresse.c $(HUB_SANS_MAIN) $(GNSS_LIB_SAN) $(HUB_LIBS) -o $@
$(B)/test-ai-adresse-vg: tests/test_ai_adresse.c $(HUB_SANS_MAIN) $(HUB_HDR) $(GNSS_LIB) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ai_adresse.c $(HUB_SANS_MAIN) $(GNSS_LIB) $(HUB_LIBS) -o $@

.PHONY: check-ai-reglages valgrind-ai-reglages essai-ia-reglages essai-ia-jeton
check: check-ai-reglages essai-ia-reglages essai-ia-jeton
check-ai-reglages: $(B)/test-ai-fournisseurs-san $(B)/test-ai-adresse-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ai-fournisseurs-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ai-adresse-san
valgrind: valgrind-ai-reglages
valgrind-ai-reglages: $(B)/test-ai-fournisseurs-vg $(B)/test-ai-adresse-vg
	$(VG) $(B)/test-ai-fournisseurs-vg
	$(VG) $(B)/test-ai-adresse-vg
# De bout en bout : le hub C (assainisseurs) sur une base jetable, de faux fournisseurs des deux formats
# sur 127.0.0.1 (MH_IA_ESSAI_BASE, réservée aux essais), clés fictives ; puis la page dans Chromium.
essai-ia-reglages: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_ia_reglages.py --c $(B)/mh-backoffice-san
# Le jeton d'un compte IA ne part ni en clair ni vers un autre hôte : le vrai rtkc-mcp contre de faux
# hubs de la boucle locale, sans base (tests/test_mcp.c pour les mêmes règles sans TLS).
essai-ia-jeton: $(B)/mh-mcp-san $(B)/localhost-detourne.so
	$(PYTHON) -I tools/essai_ia_jeton.py --c $(B)/mh-mcp-san --detour $(B)/localhost-detourne.so
# « localhost » détourné vers une autre machine, chargé par LD_PRELOAD (rien ne sort de ce poste).
ALL_C += tools/localhost_detourne.c
$(B)/localhost-detourne.so: tools/localhost_detourne.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -shared -fPIC tools/localhost_detourne.c -ldl -o $@

# Aperçus gardés en mémoire jusqu'à l'envoi (src/ai_apercus.c) : liens, durée, bornes, un seul envoi, fils
# concurrents ; puis fuzz des numéros et de l'ordre des gestes.
AI_APERCUS_SRC = src/ai_apercus.c src/auth.c src/b64.c src/buf.c src/text.c
HUB_SRC += src/ai_apercus.c
ALL_C += tests/test_ai_apercus.c fuzz/fuzz_ai_apercus.c
$(B)/mh-backoffice: $(B)/ai_apercus.o
$(B)/mh-backoffice-san: src/ai_apercus.c src/ai_apercus.h
# L'heure des aperçus ne s'avance (MH_APERCU_ESSAI_AVANCE) que dans le binaire d'essai.
$(B)/mh-backoffice-san: CPPFLAGS += -DMH_APERCU_ESSAI
$(B)/test-ai-apercus-san: tests/test_ai_apercus.c $(AI_APERCUS_SRC) src/ai_apercus.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_ai_apercus.c $(AI_APERCUS_SRC) -ljansson -largon2 -lcrypto -lpthread -o $@
$(B)/test-ai-apercus-vg: tests/test_ai_apercus.c $(AI_APERCUS_SRC) src/ai_apercus.h | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_ai_apercus.c $(AI_APERCUS_SRC) -ljansson -largon2 -lcrypto -lpthread -o $@
.PHONY: check-ai-apercus valgrind-ai-apercus
check: check-ai-apercus
check-ai-apercus: $(B)/test-ai-apercus-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-ai-apercus-san
valgrind: valgrind-ai-apercus
valgrind-ai-apercus: $(B)/test-ai-apercus-vg
	$(VG) $(B)/test-ai-apercus-vg

FUZZ_TARGETS += fuzz_ai_fournisseurs fuzz_ai_adresse fuzz_ai_apercus
$(B)/fuzz_ai_apercus: fuzz/fuzz_ai_apercus.c $(AI_APERCUS_SRC) src/ai_apercus.h | $(B)
	$(FUZZ_AI) $< $(AI_APERCUS_SRC) -ljansson -largon2 -lcrypto -lpthread -o $@
FUZZ_AI = $(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all
$(B)/fuzz_ai_fournisseurs: fuzz/fuzz_ai_fournisseurs.c $(AI_FOURN_SRC) src/ai_fournisseurs.h | $(B)
	$(FUZZ_AI) $< $(AI_FOURN_SRC) -ljansson -largon2 -lcrypto -lm -o $@
$(B)/fuzz_ai_adresse: fuzz/fuzz_ai_adresse.c $(HUB_SANS_MAIN) $(HUB_HDR) $(GNSS_LIB_FUZZ) | $(B)
	$(FUZZ_AI) $< $(HUB_SANS_MAIN) $(GNSS_LIB_FUZZ) $(HUB_LIBS) -o $@
