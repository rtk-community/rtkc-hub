# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# DNS dynamique : répartition de charge qui sert aussi de secours (note de conception :
# docs/conception/dns-repartition-secours.md), PROPRE AU HUB C, tout éteint par défaut.
#   src/dns_repartition.c  calcul pur (réglages, hystérésis, liste voulue)
#   src/dns_fournisseur.c  couche fournisseur (Cloudflare, OVH) : lecture, différence, écriture
#   src/routes_dns_repartition.c  routes d'administration, cycle, journal, retour arrière
# Essais : tests/test_dns_repartition.c (sans réseau), fuzz/fuzz_dns_repartition.c, et
# tools/essai_dns_repartition.py (hub C + FAUX fournisseur sur 127.0.0.1 : jamais un vrai fournisseur).
DNSR_PUR = src/dns_repartition.c src/dns_fournisseur.c src/dns.c src/json.c src/b64.c src/buf.c src/text.c src/http.c
DNSR_LIBS = -levent_openssl -levent_pthreads -levent -lssl -lcrypto -ljansson -lpthread -lm
HUB_SRC += src/dns_repartition.c src/dns_fournisseur.c src/routes_dns_repartition.c
ALL_C += tests/test_dns_repartition.c fuzz/fuzz_dns_repartition.c
FUZZ_TARGETS += fuzz_dns_repartition
$(B)/mh-backoffice: $(B)/dns_repartition.o $(B)/dns_fournisseur.o $(B)/routes_dns_repartition.o
$(B)/mh-backoffice-san: src/dns_repartition.c src/dns_fournisseur.c src/routes_dns_repartition.c src/dns_repartition.h src/dns_fournisseur.h
# L'adresse de base du fournisseur n'est réglable (variable MH_DNS_ESSAI_BASE) que dans le binaire d'essai.
$(B)/mh-backoffice-san: CPPFLAGS += -DMH_DNS_ESSAI

$(B)/test-dns-repartition-san: tests/test_dns_repartition.c $(DNSR_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(SAN) tests/test_dns_repartition.c $(DNSR_PUR) $(DNSR_LIBS) -o $@
$(B)/test-dns-repartition-vg: tests/test_dns_repartition.c $(DNSR_PUR) $(HUB_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(WARN) $(VGFLAGS) tests/test_dns_repartition.c $(DNSR_PUR) $(DNSR_LIBS) -o $@
$(B)/fuzz_dns_repartition: fuzz/fuzz_dns_repartition.c $(DNSR_PUR) $(HUB_HDR) | $(B)
	$(FUZZ_CC) $(CPPFLAGS) -std=$(STD) -D_POSIX_C_SOURCE=200809L -g -O1 -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all $< $(DNSR_PUR) $(DNSR_LIBS) -o $@

.PHONY: dns-repartition-check dns-repartition-valgrind fuzz-dns-repartition essai-dns-repartition
check: dns-repartition-check essai-dns-repartition
dns-repartition-check: $(B)/test-dns-repartition-san
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1 $(B)/test-dns-repartition-san
valgrind: dns-repartition-valgrind
dns-repartition-valgrind: $(B)/test-dns-repartition-vg
	$(VG) $(B)/test-dns-repartition-vg
fuzz: fuzz-dns-repartition
fuzz-dns-repartition: $(B)/fuzz_dns_repartition
	mkdir -p fuzz/corpus/fuzz_dns_repartition
	$(B)/fuzz_dns_repartition -max_total_time=$(FUZZ_SECONDS) -max_len=65536 -timeout=10 -rss_limit_mb=2048 \
	  -print_final_stats=1 fuzz/corpus/fuzz_dns_repartition fuzz/seeds/fuzz_dns_repartition
# De bout en bout : hub C seul sur une base jetable (127.0.0.1) et FAUX fournisseur DNS (127.0.0.1).
essai-dns-repartition: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_dns_repartition.py --c $(B)/mh-backoffice-san
# Le DNS dynamique dit ce qu'il fait (alertes, relecture après échec, garde-fous) : même faux fournisseur local.
.PHONY: essai-dns-verite
check: essai-dns-verite
essai-dns-verite: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_dns_verite.py --c $(B)/mh-backoffice-san
