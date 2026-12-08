// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la page des métriques (src/admin/metriques.c, src/ntrip/admin.c ;
// docs/contrats/metrics.md) : échappement des étiquettes, compteurs, page entière relue par un
// petit lecteur du format texte (tests/prometheus.h), liste exacte des familles, et coût de la
// page avec 10 000 rovers et 1 000 bases simulés.

#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "admin/metriques.h"
#include "harnais.h"
#include "ntrip/interne.h"
#include "prometheus.h"

static void essai_echapper(void)
{
	char s[64];
	size_t n;
	VERIFIE(metriques_echapper("BASE1", s, sizeof s, &n));
	VERIFIE_CHAINES(s, "BASE1");
	VERIFIE_ENTIERS(n, 5);
	VERIFIE(metriques_echapper("", s, sizeof s, &n));
	VERIFIE_CHAINES(s, "");
	VERIFIE_ENTIERS(n, 0);
	VERIFIE(metriques_echapper("a\"b\\c", s, sizeof s, &n));
	VERIFIE_CHAINES(s, "a\\\"b\\\\\\\\c");
	VERIFIE(metriques_echapper("x\ny", s, sizeof s, &n));
	VERIFIE_CHAINES(s, "x\\\\x0Ay"); // octet de contrôle : le texte « \x0A »
	VERIFIE(metriques_echapper("\xC3\xA9t\x7F", s, sizeof s, &n));
	VERIFIE_CHAINES(s, "\\\\xC3\\\\xA9t\\\\x7F");
	// Deux noms différents, deux valeurs différentes : le texte « \xC3 » et l'octet 0xC3.
	char t[64];
	VERIFIE(metriques_echapper("\\xC3", t, sizeof t, &n));
	VERIFIE(metriques_echapper("\xC3", s, sizeof s, &n));
	VERIFIE(strcmp(s, t) != 0);
	// Pire cas : 5 octets par octet, plus l'octet nul.
	VERIFIE(metriques_echapper("\x01\x02", s, 11, &n));
	VERIFIE_ENTIERS(n, 10);
	VERIFIE(!metriques_echapper("\x01\x02", s, 10, &n));
	VERIFIE_CHAINES(s, "");
	VERIFIE(!metriques_echapper("abc", s, 3, &n));
	VERIFIE(metriques_echapper("abc", s, 4, &n));
	VERIFIE(!metriques_echapper("a", s, 0, &n));
}

// Page d'un état et de compteurs donnés ; relue, elle doit être bonne.
[[nodiscard]] static char *page(struct metriques_etat *e, const struct metriques_compteurs *m, size_t *n)
{
	char *t = nullptr;
	VERIFIE(metriques_ecrire(e, m, &t, n));
	if (t == nullptr) {
		return nullptr;
	}
	struct prom_lecture l;
	bool bonne = prom_lire(t, *n, &l);
	if (!bonne) {
		(void)fprintf(stderr, "page refusée, ligne %zu : %s\n%.*s\n", l.ligne, l.erreur, (int)*n, t);
	}
	VERIFIE(bonne);
	return t;
}

[[nodiscard]] static unsigned long long valeur(const char *t, size_t n, const char *serie)
{
	unsigned long long v = 0;
	bool la = prom_valeur(t, n, serie, &v);
	if (!la) {
		(void)fprintf(stderr, "série absente : %s\n", serie);
	}
	VERIFIE(la);
	return v;
}

// Liste exacte des familles, dans l'ordre (contrat § 3).
static const char *const FAMILLES[] = {
	"caster_uptime_seconds", "caster_connections", "caster_clients", "caster_rtcm_packets_total",
	"caster_rtcm_bytes_total", "caster_rtcm_last_packet_age_seconds", "caster_info",
	"caster_start_time_seconds", "caster_virtual_rovers", "caster_vbs_upstream_connections",
	"caster_connections_closed_total", "caster_disconnects_total", "caster_received_bytes_total",
	"caster_sent_bytes_total", "caster_access_refusals_total", "caster_http_error_responses_total",
	"caster_bans_total", "caster_ban_tracked_addresses", "caster_quota_tracked_addresses", "caster_max_clients",
	"caster_alerts_total", "caster_near_switches_total", "caster_config_reloads_total", "caster_events_enabled",
	"caster_events_socket_connected", "caster_events_sent_total", "caster_events_dropped_total",
	"caster_gelf_sent_total", "caster_gelf_dropped_total", "caster_history_lines_total",
	"caster_history_errors_total",
	"caster_connections_accepted_total", "caster_banned_connections_total", "caster_events_dropped_by_reason_total",
	"caster_events_socket_queued_bytes", "caster_relay_refusals_total",
	"caster_clickhouse_enabled", "caster_clickhouse_up", "caster_clickhouse_queue_events",
	"caster_clickhouse_inserted_total", "caster_clickhouse_dropped_total", "caster_clickhouse_failures_total",
	"caster_clickhouse_abandoned_total", "caster_clickhouse_partitions_dropped_total",
	"caster_wasm_modules", "caster_wasm_calls_total", "caster_wasm_errors_total", "caster_wasm_filter_frames_total",
	"caster_config_revision", "caster_config_modified_locally",
};

static void essai_page_vide(void)
{
	struct metriques_etat e = {0};
	struct metriques_compteurs m = {0};
	size_t n;
	char *t = page(&e, &m, &n);
	if (t == nullptr) {
		return;
	}
	struct prom_lecture l;
	VERIFIE(prom_lire(t, n, &l));
	size_t nb = sizeof FAMILLES / sizeof FAMILLES[0];
	VERIFIE_ENTIERS(l.familles, nb);
	// Familles dans l'ordre du contrat, et rien d'autre.
	const char *p = t;
	size_t k = 0;
	while ((p = strstr(p, "# HELP ")) != nullptr) {
		p += 7;
		size_t m2 = strcspn(p, " ");
		VERIFIE(k < nb && strlen(FAMILLES[k]) == m2 && memcmp(p, FAMILLES[k], m2) == 0);
		k++;
	}
	VERIFIE_ENTIERS(k, nb);
	// Toujours écrites, même à 0 ; aucune ligne par base sans base.
	VERIFIE_ENTIERS(l.echantillons, 137); // 76, 9 du bilan (§ 3.4), 4 GELF et historique (historique-gelf.md), relais_retire, les 4 caster_relay_refusals_total, les 8 ClickHouse, l'alerte tls_poignee (étape 9), et quarantaine (source, refus) et arret_urgence (client) de l'API Protobuf ; modules WebAssembly (§ 3.5) : 4 + 2 + 12 + 3, le refus regle_wasm, les alertes wasm_erreurs et wasm_mis_de_cote, et les 2 modules mis de côté ; les 2 de la révision du hub (§ 3.6) ; adresse_bloquee (source, client) ; la raison de bascule vbs_sortie (mission 51)
	VERIFIE(strstr(t, "mountpoint=") == nullptr);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"source\",reason=\"relais_retire\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"source\",reason=\"quarantaine\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"client\",reason=\"arret_urgence\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"source\",reason=\"adresse_bloquee\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"client\",reason=\"adresse_bloquee\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_access_refusals_total{reason=\"quarantaine\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_relay_refusals_total{reason=\"statut_refuse\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_relay_refusals_total{reason=\"autre\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections{type=\"other\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_info{version=\"" CASTER_VERSION "\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"client\",reason=\"autre\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_http_error_responses_total{code=\"other\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections_accepted_total"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_banned_connections_total"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_dropped_by_reason_total{reason=\"memoire\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_socket_queued_bytes"), 0);
	free(t);
}

static void essai_compteurs(void)
{
	struct metriques_compteurs m = {0};
	metriques_fin(&m, MX_SOURCE, "delai_lecture", 100, 7);
	metriques_fin(&m, MX_SOURCE, "inconnue", 5, 0);
	metriques_fin(&m, MX_SOURCE, nullptr, 1, 0);
	metriques_fin(&m, MX_CLIENT, "retard", 9, 300);
	metriques_fin(&m, MX_CLIENT, "fin_lue", 0, 20);
	metriques_fin(&m, MX_SOURCE, "quarantaine", 0, 0);
	metriques_fin(&m, MX_CLIENT, "arret_urgence", 0, 0);
	metriques_fin(&m, MX_SOURCE, "adresse_bloquee", 0, 0);
	metriques_fin(&m, MX_CLIENT, "adresse_bloquee", 0, 0);
	metriques_fin(&m, MX_VBS, "fin_lue", 40, 50);
	metriques_fin(&m, MX_ADM, "fin_lue", 1000, 1000);
	metriques_fin(&m, MX_AUTRE, nullptr, 1000, 1000);
	metriques_fin(&m, MX_TYPES, nullptr, 0, 0); // hors liste : « other »
	metriques_refus(&m, "mot_de_passe_faux");
	metriques_refus(&m, "mot_de_passe_faux");
	metriques_refus(&m, "quota_adresse");
	metriques_refus(&m, "quarantaine");
	metriques_refus(&m, "nouvelle_raison");
	metriques_refus(&m, nullptr);
	metriques_erreur_http(&m, 404);
	metriques_erreur_http(&m, 431);
	metriques_erreur_http(&m, 418);
	metriques_alerte(&m, ALERTE_MAX_CLIENTS, 12);
	metriques_alerte(&m, ALERTE_MEMOIRE, 1);
	metriques_alerte(&m, ALERTE_MEMOIRE, 2);
	metriques_alerte(&m, ALERTE_TABLE_BANS, 1);
	metriques_alerte(&m, ALERTE_DESCRIPTEURS, 4);
	metriques_alerte(&m, ALERTE_CLE, 1);
	metriques_alerte(&m, ALERTE_TLS, 5);
	metriques_alerte(&m, ALERTE_WASM, 2);
	metriques_alerte(&m, EVENEMENTS_ALERTES, 99); // hors liste : ignorée
	metriques_refus(&m, "regle_wasm");
	metriques_wasm_appel(&m, WASM_REGLE);
	metriques_wasm_appel(&m, WASM_FILTRE);
	metriques_wasm_appel(&m, WASM_FILTRE);
	metriques_wasm_appel(&m, WASM_CROCHETS); // hors liste : ignoré
	metriques_wasm_erreur(&m, WASM_REGLE, WASM_ERR_PLAFOND);
	metriques_wasm_erreur(&m, WASM_FILTRE, WASM_ERR_SORTIE);
	metriques_wasm_erreur(&m, WASM_FILTRE, WASM_ERR_SORTIE);
	metriques_wasm_erreur(&m, WASM_FILTRE, WASM_ERREURS); // hors liste : ignorée
	metriques_wasm_trame(&m, MX_WASM_RETIREE);
	metriques_wasm_trame(&m, MX_WASM_CHANGEE);
	metriques_wasm_trame(&m, MX_WASM_CHANGEE);
	metriques_bascule(&m, "vbs_repli");
	metriques_bascule(&m, "vbs_sortie");
	metriques_bascule(&m, "vbs_sortie");
	metriques_bascule(&m, "base_plus_proche");
	metriques_bascule(&m, "?");
	metriques_refus_amont(&m, "statut_refuse");
	metriques_refus_amont(&m, "statut_refuse");
	metriques_refus_amont(&m, "montage_inconnu");
	metriques_refus_amont(&m, "?");
	metriques_refus_amont(&m, nullptr);
	m.bans = 3;
	for (int k = 0; k < 4; k++) {
		metriques_acceptee(&m);
	}
	metriques_bannie(&m);
	metriques_bannie(&m);
	struct metriques_etat e = {.recus_source = 1000, .envoyes_client = 2, .recus_vbs = 1, .envoyes_vbs = 1,
				   .evt_actif = true, .evt_jetes = 15, .evt_jetes_raison = {1, 2, 3, 4, 5},
				   .evt_en_attente = 4608, .wasm_actifs = {1, 3}, .wasm_absents = {0, 2},
				   .wasm_ecartes = {0, 1}};
	size_t n;
	char *t = page(&e, &m, &n);
	if (t == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections_closed_total{type=\"source\"}"), 5);
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections_closed_total{type=\"client\"}"), 4);
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections_closed_total{type=\"vbs\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections_closed_total{type=\"adm\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections_closed_total{type=\"other\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"source\",reason=\"delai_lecture\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"source\",reason=\"autre\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"client\",reason=\"retard\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"client\",reason=\"fin_lue\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"source\",reason=\"quarantaine\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"client\",reason=\"arret_urgence\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"source\",reason=\"adresse_bloquee\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_disconnects_total{type=\"client\",reason=\"adresse_bloquee\"}"), 1);
	// Octets : fermées + ouvertes ; ceux d'une connexion « adm » ou « other » ne comptent pas.
	VERIFIE_ENTIERS(valeur(t, n, "caster_received_bytes_total{type=\"source\"}"), 1106);
	VERIFIE_ENTIERS(valeur(t, n, "caster_sent_bytes_total{type=\"client\"}"), 322);
	VERIFIE_ENTIERS(valeur(t, n, "caster_received_bytes_total{type=\"vbs\"}"), 41);
	VERIFIE_ENTIERS(valeur(t, n, "caster_sent_bytes_total{type=\"vbs\"}"), 51);
	VERIFIE_ENTIERS(valeur(t, n, "caster_access_refusals_total{reason=\"mot_de_passe_faux\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_access_refusals_total{reason=\"quota_adresse\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_access_refusals_total{reason=\"quarantaine\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_access_refusals_total{reason=\"autre\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_http_error_responses_total{code=\"404\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_http_error_responses_total{code=\"431\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_http_error_responses_total{code=\"other\"}"), 1);
	// Les rangs de enum alerte donnent les raisons du contrat des événements.
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"max_clients\"}"), 12);
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"memoire\"}"), 3);
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"table_bans_pleine\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"descripteurs\"}"), 4);
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"cle_changee\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"tls_poignee\"}"), 5);
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"wasm_erreurs\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_access_refusals_total{reason=\"regle_wasm\"}"), 1);
	// Modules WebAssembly (§ 3.5) : rangs de enum wasm_crochet et enum wasm_erreur.
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_modules{hook=\"regle_acces\",state=\"actif\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_modules{hook=\"regle_acces\",state=\"absent\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_modules{hook=\"filtre_rtcm\",state=\"actif\"}"), 3);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_modules{hook=\"filtre_rtcm\",state=\"absent\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_modules{hook=\"regle_acces\",state=\"mis_de_cote\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_modules{hook=\"filtre_rtcm\",state=\"mis_de_cote\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_alerts_total{reason=\"wasm_mis_de_cote\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_calls_total{hook=\"regle_acces\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_calls_total{hook=\"filtre_rtcm\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_errors_total{hook=\"regle_acces\",reason=\"plafond_instructions\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_errors_total{hook=\"filtre_rtcm\",reason=\"sortie_refusee\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_errors_total{hook=\"filtre_rtcm\",reason=\"memoire\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_filter_frames_total{result=\"retiree\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_filter_frames_total{result=\"changee\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_wasm_filter_frames_total{result=\"inchangee\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_near_switches_total{reason=\"vbs_repli\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_near_switches_total{reason=\"vbs_sortie\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_near_switches_total{reason=\"base_plus_proche\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_near_switches_total{reason=\"autre\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_bans_total"), 3);
	VERIFIE_ENTIERS(valeur(t, n, "caster_connections_accepted_total"), 4);
	VERIFIE_ENTIERS(valeur(t, n, "caster_banned_connections_total"), 2);
	// Raisons des événements jetés : ordre de enum evt_jet, somme égale au total.
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_dropped_total"), 15);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_dropped_by_reason_total{reason=\"non_connectee\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_dropped_by_reason_total{reason=\"pleine\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_dropped_by_reason_total{reason=\"erreur\"}"), 3);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_dropped_by_reason_total{reason=\"invalide\"}"), 4);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_dropped_by_reason_total{reason=\"memoire\"}"), 5);
	VERIFIE_ENTIERS(valeur(t, n, "caster_events_socket_queued_bytes"), 4608);
	VERIFIE_ENTIERS(valeur(t, n, "caster_relay_refusals_total{reason=\"statut_refuse\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_relay_refusals_total{reason=\"montage_inconnu\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_relay_refusals_total{reason=\"reponse_illisible\"}"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_relay_refusals_total{reason=\"autre\"}"), 2);
	free(t);
	// ClickHouse : valeurs recopiées telles quelles (docs/extensions/clickhouse.md § 5).
	struct metriques_etat ec = {.ch_actif = true, .ch_joignable = true, .ch_file = 7, .ch_inseres = 1234,
				    .ch_jetes = 56, .ch_echecs = 9, .ch_abandons = 5, .ch_partitions = 3};
	t = page(&ec, &m, &n);
	if (t == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_enabled"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_up"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_queue_events"), 7);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_inserted_total"), 1234);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_dropped_total"), 56);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_failures_total"), 9);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_abandoned_total"), 5);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clickhouse_partitions_dropped_total"), 3);
	// Sans révision du hub : 0 et 0.
	VERIFIE_ENTIERS(valeur(t, n, "caster_config_revision"), 0);
	VERIFIE_ENTIERS(valeur(t, n, "caster_config_modified_locally"), 0);
	free(t);
	// Révision donnée par le hub (admin-protobuf.md § 6.1) : le numéro tel quel, le drapeau 0 ou 1.
	struct metriques_etat er = {.revision_hub = 41, .modifie_localement = true};
	t = page(&er, &m, &n);
	if (t == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(valeur(t, n, "caster_config_revision"), 41);
	VERIFIE_ENTIERS(valeur(t, n, "caster_config_modified_locally"), 1);
	free(t);
	er = (struct metriques_etat){.revision_hub = UINT64_MAX};
	t = page(&er, &m, &n);
	if (t == nullptr) {
		return;
	}
	VERIFIE(strstr(t, "\ncaster_config_revision 18446744073709551615\n") != nullptr);
	VERIFIE(strstr(t, "\ncaster_config_modified_locally 0\n") != nullptr);
	free(t);
	// Un compteur ne repasse jamais par 0 : il sature.
	struct metriques_compteurs z = {.recus_source = UINT64_MAX - 1, .acceptees = UINT64_MAX, .bannies = UINT64_MAX};
	metriques_fin(&z, MX_SOURCE, nullptr, 10, 0);
	VERIFIE(z.recus_source == UINT64_MAX);
	metriques_acceptee(&z);
	metriques_bannie(&z);
	VERIFIE(z.acceptees == UINT64_MAX && z.bannies == UINT64_MAX);
	struct metriques_etat e2 = {.recus_source = 5};
	t = page(&e2, &z, &n);
	if (t != nullptr) {
		VERIFIE(strstr(t, "caster_received_bytes_total{type=\"source\"} 18446744073709551615\n") != nullptr);
		free(t);
	}
}

static void essai_montages(void)
{
	struct metriques_montage b[] = {
		{.nom = "ZETA", .clients = 2, .paquets = 10, .octets = 300, .age_s = 4},
		{.nom = "ALPHA", .clients = 0, .paquets = 0, .octets = 0, .age_s = -1},
		{.nom = "a\"b\\c\nd\xC3\xA9", .clients = 1, .paquets = 1, .octets = 25, .age_s = 0},
		{.nom = "\\xC3", .clients = 7, .paquets = 1, .octets = 1, .age_s = 1},
		{.nom = "\xC3", .clients = 8, .paquets = 1, .octets = 1, .age_s = 1},
	};
	struct metriques_etat e = {.montages = b, .nb_montages = sizeof b / sizeof b[0], .uptime_s = 12};
	struct metriques_compteurs m = {0};
	size_t n;
	char *t = page(&e, &m, &n);
	if (t == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(valeur(t, n, "caster_clients{mountpoint=\"ZETA\"}"), 2);
	VERIFIE_ENTIERS(valeur(t, n, "caster_rtcm_packets_total{mountpoint=\"ZETA\"}"), 10);
	VERIFIE_ENTIERS(valeur(t, n, "caster_rtcm_bytes_total{mountpoint=\"ZETA\"}"), 300);
	VERIFIE_ENTIERS(valeur(t, n, "caster_rtcm_last_packet_age_seconds{mountpoint=\"ZETA\"}"), 4);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clients{mountpoint=\"ALPHA\"}"), 0);
	// Pas de paquet : pas d'âge.
	unsigned long long v;
	VERIFIE(!prom_valeur(t, n, "caster_rtcm_last_packet_age_seconds{mountpoint=\"ALPHA\"}", &v));
	VERIFIE_ENTIERS(valeur(t, n, "caster_clients{mountpoint=\"a\\\"b\\\\\\\\c\\\\x0Ad\\\\xC3\\\\xA9\"}"), 1);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clients{mountpoint=\"\\\\\\\\xC3\"}"), 7);
	VERIFIE_ENTIERS(valeur(t, n, "caster_clients{mountpoint=\"\\\\xC3\"}"), 8);
	VERIFIE_ENTIERS(valeur(t, n, "caster_uptime_seconds"), 12);
	// Ordre des octets du nom.
	const char *a = strstr(t, "caster_clients{mountpoint=\"ALPHA\"}");
	const char *z = strstr(t, "caster_clients{mountpoint=\"ZETA\"}");
	const char *q = strstr(t, "caster_clients{mountpoint=\"a");
	const char *c = strstr(t, "caster_clients{mountpoint=\"\\\\\\\\xC3\"}"); // texte « \xC3 » (0x5C)
	const char *o = strstr(t, "caster_clients{mountpoint=\"\\\\xC3\"}");         // octet 0xC3
	VERIFIE(a != nullptr && z != nullptr && q != nullptr && c != nullptr && o != nullptr && a < z && z < c &&
		c < q && q < o);
	free(t);
}

static void essai_lecteur(void)
{
	// Le lecteur refuse ce que la page ne doit jamais contenir (sinon les essais ne prouvent rien).
	static const char *const mauvaises[] = {
		"",
		"x 1",
		"# HELP a_total t\n# TYPE a_total gauge\na_total 1\n",
		"# HELP a t\n# TYPE a counter\na 1\n",
		"# HELP a t\na 1\n",
		"# HELP a t\n# TYPE a gauge\nb 1\n",
		"# HELP a t\n# TYPE a gauge\na{x=\"1\"} 1\na{x=\"1\"} 2\n",
		"# HELP a t\n# TYPE a gauge\na{x=\"\\q\"} 1\n",
		"# HELP a t\n# TYPE a gauge\na{x=\"\xC3\xA9\"} 1\n",
		"# HELP a t\n# TYPE a gauge\na{x=\"1\",x=\"2\"} 1\n",
		"# HELP a t\n# TYPE a gauge\na 1 1700000000\n",
		"# HELP a t\n# TYPE a gauge\na 1.5\n",
		"# HELP a t\n# TYPE a gauge\na 1\r\n",
		"# HELP a t\n# TYPE a gauge\na 1\n# HELP b t\n# TYPE b gauge\nb 1\n# HELP a t\n# TYPE a gauge\n",
		"# HELP a t\n# TYPE a gauge\na{x=\"1\",} 1\n",
		"# HELP a t\\n\n# TYPE a gauge\na 1\n",
	};
	for (size_t k = 0; k < sizeof mauvaises / sizeof mauvaises[0]; k++) {
		struct prom_lecture l;
		bool lue = prom_lire(mauvaises[k], strlen(mauvaises[k]), &l);
		if (lue) {
			(void)fprintf(stderr, "page acceptée à tort : %s\n", mauvaises[k]);
		}
		VERIFIE(!lue);
	}
	static const char bonne[] = "# HELP a_total t\n# TYPE a_total counter\na_total{x=\"\\\"\\\\\\n\",y=\"\"} 18446744073709551615\n";
	struct prom_lecture l;
	VERIFIE(prom_lire(bonne, sizeof bonne - 1, &l));
	VERIFIE_ENTIERS(l.echantillons, 1);
}

[[nodiscard]] static double ms_depuis(const struct timespec *t0)
{
	struct timespec t1;
	clock_gettime(CLOCK_MONOTONIC, &t1);
	return (double)(t1.tv_sec - t0->tv_sec) * 1e3 + (double)(t1.tv_nsec - t0->tv_nsec) / 1e6;
}

// Coût de la page : 10 000 rovers (dont 2 000 d'un point de montage virtuel) et 1 000 bases.
static void essai_cout(void)
{
	enum { ROVERS = 10000, BASES = 1000, CASES = 1024 };
	struct service *s = calloc(1, sizeof *s);
	struct connexion *c = calloc(ROVERS + BASES, sizeof *c);
	struct base_vivante *b = calloc(BASES, sizeof *b);
	char *noms = calloc(BASES, 16);
	struct base_vivante **cases = calloc(CASES, sizeof *cases);
	VERIFIE(s != nullptr && c != nullptr && b != nullptr && noms != nullptr && cases != nullptr);
	if (s == nullptr || c == nullptr || b == nullptr || noms == nullptr || cases == nullptr) {
		free(s);
		free(c);
		free(b);
		free(noms);
		free(cases);
		return;
	}
	s->bases = cases;
	s->nb_cases_bases = CASES;
	s->debut_ms = service_millisecondes();
	struct etat_source src = {0};
	for (size_t k = 0; k < BASES; k++) {
		(void)snprintf(noms + 16 * k, 16, "BASE%04zu", k);
		b[k].mountpoint = noms + 16 * k;
		b[k].paquets = k + 1;
		b[k].octets = 100 * (k + 1);
		b[k].dernier_paquet = service_secondes();
		b[k].suivante_hachage = cases[k % CASES];
		cases[k % CASES] = &b[k];
		struct connexion *x = &c[ROVERS + k];
		x->src = &src;
		x->octets = 1000;
		b[k].source = x;
	}
	s->nb_bases = BASES;
	for (size_t k = 0; k < ROVERS; k++) {
		struct connexion *r = &c[k];
		r->flux_rover = true;
		r->etat = CNX_ROVER;
		r->octets = 10;
		r->abonnement = &b[k % BASES];
		b[k % BASES].nb_abonnes++;
		r->virtuel = k % 5 == 0;
	}
	for (size_t k = 0; k + 1 < ROVERS + BASES; k++) {
		c[k].suivante = &c[k + 1];
	}
	s->connexions = &c[0];
	s->nb_connexions = ROVERS + BASES;
	char *t = nullptr;
	size_t n = 0;
	double meilleur = 1e9;
	for (int essai = 0; essai < 5; essai++) {
		struct timespec t0;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		free(t);
		bool ok = admin_metriques(s, &t, &n);
		double ms = ms_depuis(&t0);
		VERIFIE(ok);
		meilleur = ms < meilleur ? ms : meilleur;
	}
	printf("coût de la page : %.2f ms (meilleur de 5) pour %d rovers et %d bases, %zu octets\n", meilleur, ROVERS,
	       BASES, n);
	// Borne large (valgrind et ASan passent aussi par ici) : la mesure est le chiffre imprimé.
	VERIFIE(meilleur < 2000.0);
	if (t != nullptr) {
		struct prom_lecture l;
		VERIFIE(prom_lire(t, n, &l));
		VERIFIE_ENTIERS(valeur(t, n, "caster_connections{type=\"client\"}"), ROVERS);
		VERIFIE_ENTIERS(valeur(t, n, "caster_connections{type=\"source\"}"), BASES);
		VERIFIE_ENTIERS(valeur(t, n, "caster_virtual_rovers{served_by=\"base\"}"), ROVERS / 5);
		VERIFIE_ENTIERS(valeur(t, n, "caster_sent_bytes_total{type=\"client\"}"), 10 * ROVERS);
		VERIFIE_ENTIERS(valeur(t, n, "caster_received_bytes_total{type=\"source\"}"), 1000 * BASES);
		VERIFIE_ENTIERS(valeur(t, n, "caster_clients{mountpoint=\"BASE0007\"}"), ROVERS / BASES);
		VERIFIE_ENTIERS(valeur(t, n, "caster_rtcm_bytes_total{mountpoint=\"BASE0999\"}"), 100000);
		VERIFIE_ENTIERS(l.echantillons, 137 + 4 * BASES);
	}
	free(t);
	free(s);
	free(c);
	free(b);
	free(noms);
	free(cases);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_echapper);
	ESSAI(essai_lecteur);
	ESSAI(essai_page_vide);
	ESSAI(essai_compteurs);
	ESSAI(essai_montages);
	ESSAI(essai_cout);
	return harnais_bilan();
}
