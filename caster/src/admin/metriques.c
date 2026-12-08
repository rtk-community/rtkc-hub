// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Page des métriques (docs/contrats/metrics.md) : compteurs et écriture du texte.

#define _POSIX_C_SOURCE 200809L

#include "admin/metriques.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commun/version.h"

// Listes fermées (contrat § 4), « autre » en dernier.
static const char *const FINS_SOURCE[MX_FINS_SOURCE] = {
	"fin_lue", "erreur_connexion", "delai_lecture", "chunked_illisible", "memoire", "arret", "relais_retire",
	"quarantaine", "adresse_bloquee", "autre",
};
static const char *const FINS_CLIENT[MX_FINS_CLIENT] = {
	"fin_lue", "erreur_connexion", "inactif",  "retard", "source_partie",
	"plus_autorise", "gga_trop_longue", "memoire", "arret", "arret_urgence", "adresse_bloquee", "autre",
};
static const char *const REFUS[MX_REFUS] = {
	"sans_identifiants", "authorization_illisible", "mot_de_passe_faux", "compte_desactive", "sans_droit",
	"plafond_sessions",  "montage_pris",            "quota_adresse",     "quarantaine", "regle_wasm", "autre",
};
static const int CODES[MX_CODES - 1] = {400, 401, 403, 404, 409, 413, 431, 501, 503};
static const char *const ALERTES[MX_ALERTES] = {
	"max_clients", "table_bans_pleine", "descripteurs", "memoire", "cle_changee", "tls_poignee", "wasm_erreurs",
	"wasm_mis_de_cote",
};
// Modules WebAssembly (§ 4.8) : mêmes noms que src/wasm/moteur.h (wasm_nom_crochet, wasm_nom_erreur).
static const char *const WASM_CROCHETS_NOMS[MX_WASM_CROCHETS] = {"regle_acces", "filtre_rtcm"};
static const char *const WASM_ERREURS_NOMS[MX_WASM_ERREURS] = {
	"piege", "plafond_instructions", "sortie_refusee", "entree_trop_longue", "module_absent", "memoire",
};
static const char *const WASM_TRAMES_NOMS[MX_WASM_TRAMES] = {
	[MX_WASM_INCHANGEE] = "inchangee", [MX_WASM_CHANGEE] = "changee", [MX_WASM_RETIREE] = "retiree",
};
static const char *const BASCULES[MX_BASCULES] = {
	"base_plus_proche", "base_ecartee", "vbs", "vbs_repli", "vbs_sortie", "autre",
};
static const char *const REFUS_AMONT[MX_REFUS_AMONT] = {
	"statut_refuse", "montage_inconnu", "reponse_illisible", "autre",
};
static const char *const JETS[MX_JETS] = {
	"non_connectee", "pleine", "erreur", "invalide", "memoire", "retard",
};
static const char *const TYPES[MX_TYPES] = {
	[MX_SOURCE] = "source", [MX_CLIENT] = "client", [MX_ADM] = "adm", [MX_VBS] = "vbs", [MX_AUTRE] = "other",
};

// Rang de `raison` dans `liste` (n entrées, la dernière « autre ») ; nullptr ou inconnue : la
// dernière.
[[nodiscard]] static size_t rang(const char *const *liste, size_t n, const char *raison)
{
	if (raison != nullptr) {
		for (size_t k = 0; k + 1 < n; k++) {
			if (strcmp(liste[k], raison) == 0) {
				return k;
			}
		}
	}
	return n - 1;
}

// Addition qui sature au lieu de repasser par 0 (un compteur ne recule jamais).
static void ajouter(uint64_t *c, uint64_t v)
{
	if (ckd_add(c, *c, v)) {
		*c = UINT64_MAX;
	}
}

void metriques_fin(struct metriques_compteurs *m, enum metriques_type type, const char *raison, uint64_t recus,
		   uint64_t envoyes)
{
	if ((unsigned int)type >= MX_TYPES) {
		type = MX_AUTRE;
	}
	ajouter(&m->fermees[type], 1);
	switch (type) {
	case MX_SOURCE:
		ajouter(&m->fins_source[rang(FINS_SOURCE, MX_FINS_SOURCE, raison)], 1);
		ajouter(&m->recus_source, recus);
		break;
	case MX_CLIENT:
		ajouter(&m->fins_client[rang(FINS_CLIENT, MX_FINS_CLIENT, raison)], 1);
		ajouter(&m->envoyes_client, envoyes);
		break;
	case MX_VBS:
		ajouter(&m->recus_vbs, recus);
		ajouter(&m->envoyes_vbs, envoyes);
		break;
	default:
		break;
	}
}

void metriques_refus(struct metriques_compteurs *m, const char *raison)
{
	ajouter(&m->refus[rang(REFUS, MX_REFUS, raison)], 1);
}

void metriques_erreur_http(struct metriques_compteurs *m, int code)
{
	size_t k = 0;
	while (k < MX_CODES - 1 && CODES[k] != code) {
		k++;
	}
	ajouter(&m->erreurs_http[k], 1);
}

void metriques_alerte(struct metriques_compteurs *m, unsigned int quoi, uint64_t nombre)
{
	if (quoi < MX_ALERTES) {
		ajouter(&m->alertes[quoi], nombre);
	}
}

void metriques_ban(struct metriques_compteurs *m)
{
	ajouter(&m->bans, 1);
}

void metriques_bascule(struct metriques_compteurs *m, const char *raison)
{
	ajouter(&m->bascules[rang(BASCULES, MX_BASCULES, raison)], 1);
}

void metriques_refus_amont(struct metriques_compteurs *m, const char *raison)
{
	ajouter(&m->refus_amont[rang(REFUS_AMONT, MX_REFUS_AMONT, raison)], 1);
}

void metriques_acceptee(struct metriques_compteurs *m)
{
	ajouter(&m->acceptees, 1);
}

void metriques_bannie(struct metriques_compteurs *m)
{
	ajouter(&m->bannies, 1);
}

void metriques_wasm_appel(struct metriques_compteurs *m, unsigned int crochet)
{
	if (crochet < MX_WASM_CROCHETS) {
		ajouter(&m->wasm_appels[crochet], 1);
	}
}

void metriques_wasm_erreur(struct metriques_compteurs *m, unsigned int crochet, unsigned int erreur)
{
	if (crochet < MX_WASM_CROCHETS && erreur < MX_WASM_ERREURS) {
		ajouter(&m->wasm_erreurs[crochet][erreur], 1);
	}
}

void metriques_wasm_trame(struct metriques_compteurs *m, enum metriques_wasm_trame t)
{
	if ((unsigned int)t < MX_WASM_TRAMES) {
		ajouter(&m->wasm_trames[t], 1);
	}
}

// ---------------------------------------------------------------------------------------------
// Écriture.

[[nodiscard]] bool metriques_echapper(const char *valeur, char *sortie, size_t n, size_t *longueur)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t j = 0;
	*longueur = 0;
	for (const unsigned char *p = (const unsigned char *)valeur; *p != '\0'; p++) {
		char t[5];
		size_t l;
		if (*p == '\\') {
			// Doublée dans la valeur (« \\ »), donc « \\\\ » dans la page : dans la valeur, une
			// barre est toujours suivie d'une barre ou de « xNN », et deux noms différents ne
			// donnent jamais la même valeur.
			t[0] = '\\';
			t[1] = '\\';
			t[2] = '\\';
			t[3] = '\\';
			l = 4;
		} else if (*p == '"') {
			t[0] = '\\';
			t[1] = '"';
			l = 2;
		} else if (*p < 0x20 || *p >= 0x7F) {
			// Le texte « \xNN » dans la valeur : sa barre est elle-même écrite « \\ ».
			t[0] = '\\';
			t[1] = '\\';
			t[2] = 'x';
			t[3] = hex[*p >> 4];
			t[4] = hex[*p & 0xF];
			l = 5;
		} else {
			t[0] = (char)*p;
			l = 1;
		}
		if (j >= n || n - j <= l) {
			if (n > 0) {
				sortie[0] = '\0';
			}
			return false;
		}
		memcpy(sortie + j, t, l);
		j += l;
	}
	if (j >= n) {
		return false;
	}
	sortie[j] = '\0';
	*longueur = j;
	return true;
}

struct texte {
	char *d;
	size_t n;
	size_t cap;
	bool echec;
};

static void grandir(struct texte *t, size_t besoin)
{
	if (t->echec) {
		return;
	}
	size_t total;
	if (ckd_add(&total, t->n, besoin) || ckd_add(&total, total, 1)) {
		t->echec = true;
		return;
	}
	if (total <= t->cap) {
		return;
	}
	size_t cap = t->cap == 0 ? 4096 : t->cap;
	while (cap < total) {
		if (ckd_mul(&cap, cap, 2)) {
			t->echec = true;
			return;
		}
	}
	char *d = realloc(t->d, cap);
	if (d == nullptr) {
		t->echec = true;
		return;
	}
	t->d = d;
	t->cap = cap;
}

static void ajouter_octets(struct texte *t, const char *s, size_t l)
{
	grandir(t, l);
	if (!t->echec) {
		memcpy(t->d + t->n, s, l);
		t->n += l;
		t->d[t->n] = '\0';
	}
}

[[gnu::format(printf, 2, 3)]] static void ecrire(struct texte *t, const char *format, ...)
{
	char tampon[512];
	va_list a;
	va_start(a, format);
	int r = vsnprintf(tampon, sizeof tampon, format, a);
	va_end(a);
	if (r < 0 || (size_t)r >= sizeof tampon) {
		t->echec = true; // ne devrait pas arriver : formats bornés écrits ici
		return;
	}
	ajouter_octets(t, tampon, (size_t)r);
}

static void famille(struct texte *t, const char *nom, const char *type, const char *aide)
{
	ecrire(t, "# HELP %s %s\n# TYPE %s %s\n", nom, aide, nom, type);
}

static void simple(struct texte *t, const char *nom, uint64_t v)
{
	ecrire(t, "%s %" PRIu64 "\n", nom, v);
}

static void etiquetee(struct texte *t, const char *nom, const char *etiquette, const char *valeur, uint64_t v)
{
	ecrire(t, "%s{%s=\"%s\"} %" PRIu64 "\n", nom, etiquette, valeur, v);
}

// Ligne d'une base : la valeur d'étiquette échappée est écrite à part (longueur non bornée).
static void par_montage(struct texte *t, const char *nom, const char *montage, uint64_t v)
{
	size_t l = strlen(montage);
	size_t cap;
	if (ckd_mul(&cap, l, 5) || ckd_add(&cap, cap, 1)) {
		t->echec = true;
		return;
	}
	char *e = malloc(cap);
	size_t le;
	if (e == nullptr || !metriques_echapper(montage, e, cap, &le)) {
		free(e);
		t->echec = true;
		return;
	}
	ecrire(t, "%s{mountpoint=\"", nom);
	ajouter_octets(t, e, le);
	ecrire(t, "\"} %" PRIu64 "\n", v);
	free(e);
}

[[nodiscard]] static uint64_t somme(uint64_t a, uint64_t b)
{
	uint64_t r;
	return ckd_add(&r, a, b) ? UINT64_MAX : r;
}

[[nodiscard]] static uint64_t positif(int64_t v)
{
	return v > 0 ? (uint64_t)v : 0;
}

[[nodiscard]] static int comparer_montages(const void *a, const void *b)
{
	const struct metriques_montage *x = a;
	const struct metriques_montage *y = b;
	return strcmp(x->nom, y->nom); // strcmp compare en unsigned char : ordre des octets
}

[[nodiscard]] bool metriques_ecrire(struct metriques_etat *e, const struct metriques_compteurs *m, char **sortie,
				    size_t *longueur)
{
	*sortie = nullptr;
	*longueur = 0;
	struct texte t = {0};
	if (e->nb_montages > 1) {
		qsort(e->montages, e->nb_montages, sizeof *e->montages, comparer_montages);
	}

	// § 3.1, reprises de l'actuel.
	famille(&t, "caster_uptime_seconds", "gauge", "Time since the caster started.");
	simple(&t, "caster_uptime_seconds", positif(e->uptime_s));
	famille(&t, "caster_connections", "gauge", "Open connections by type.");
	for (size_t k = 0; k < MX_TYPES; k++) {
		etiquetee(&t, "caster_connections", "type", TYPES[k], e->ouvertes[k]);
	}

	// § 3.2, par base vivante.
	famille(&t, "caster_clients", "gauge", "Clients connected to each mountpoint.");
	for (size_t k = 0; k < e->nb_montages; k++) {
		par_montage(&t, "caster_clients", e->montages[k].nom, e->montages[k].clients);
	}
	famille(&t, "caster_rtcm_packets_total", "counter",
		"RTCM packets received from each mountpoint since its source connected.");
	for (size_t k = 0; k < e->nb_montages; k++) {
		par_montage(&t, "caster_rtcm_packets_total", e->montages[k].nom, e->montages[k].paquets);
	}
	famille(&t, "caster_rtcm_bytes_total", "counter",
		"RTCM bytes received from each mountpoint since its source connected.");
	for (size_t k = 0; k < e->nb_montages; k++) {
		par_montage(&t, "caster_rtcm_bytes_total", e->montages[k].nom, e->montages[k].octets);
	}
	famille(&t, "caster_rtcm_last_packet_age_seconds", "gauge", "Seconds since the last RTCM packet of each mountpoint.");
	for (size_t k = 0; k < e->nb_montages; k++) {
		if (e->montages[k].age_s >= 0) {
			par_montage(&t, "caster_rtcm_last_packet_age_seconds", e->montages[k].nom,
				    (uint64_t)e->montages[k].age_s);
		}
	}

	// § 3.3, ajouts.
	famille(&t, "caster_info", "gauge", "Caster version (always 1).");
	ecrire(&t, "caster_info{version=\"%s\"} 1\n", CASTER_VERSION);
	famille(&t, "caster_start_time_seconds", "gauge", "Start time of the caster, seconds since the Unix epoch.");
	simple(&t, "caster_start_time_seconds", positif(e->debut_unix));
	famille(&t, "caster_virtual_rovers", "gauge", "Rovers of a virtual mountpoint, by what serves them.");
	etiquetee(&t, "caster_virtual_rovers", "served_by", "base", e->virtuels_base);
	etiquetee(&t, "caster_virtual_rovers", "served_by", "vbs", e->virtuels_vbs);
	etiquetee(&t, "caster_virtual_rovers", "served_by", "none", e->virtuels_attente);
	famille(&t, "caster_vbs_upstream_connections", "gauge", "Open outgoing connections to VBS casters.");
	simple(&t, "caster_vbs_upstream_connections", e->vbs_sortantes);
	famille(&t, "caster_connections_closed_total", "counter", "Connections closed since the caster started, by type.");
	for (size_t k = 0; k < MX_TYPES; k++) {
		etiquetee(&t, "caster_connections_closed_total", "type", TYPES[k], m->fermees[k]);
	}
	famille(&t, "caster_disconnects_total", "counter", "Ends of sources and rovers, by reason.");
	for (size_t k = 0; k < MX_FINS_SOURCE; k++) {
		ecrire(&t, "caster_disconnects_total{type=\"source\",reason=\"%s\"} %" PRIu64 "\n", FINS_SOURCE[k],
		       m->fins_source[k]);
	}
	for (size_t k = 0; k < MX_FINS_CLIENT; k++) {
		ecrire(&t, "caster_disconnects_total{type=\"client\",reason=\"%s\"} %" PRIu64 "\n", FINS_CLIENT[k],
		       m->fins_client[k]);
	}
	famille(&t, "caster_received_bytes_total", "counter", "Bytes received from sources and VBS casters.");
	etiquetee(&t, "caster_received_bytes_total", "type", "source", somme(m->recus_source, e->recus_source));
	etiquetee(&t, "caster_received_bytes_total", "type", "vbs", somme(m->recus_vbs, e->recus_vbs));
	famille(&t, "caster_sent_bytes_total", "counter", "Bytes queued for sending to rovers and VBS casters.");
	etiquetee(&t, "caster_sent_bytes_total", "type", "client", somme(m->envoyes_client, e->envoyes_client));
	etiquetee(&t, "caster_sent_bytes_total", "type", "vbs", somme(m->envoyes_vbs, e->envoyes_vbs));
	famille(&t, "caster_access_refusals_total", "counter", "Connections refused by access control, by reason.");
	for (size_t k = 0; k < MX_REFUS; k++) {
		etiquetee(&t, "caster_access_refusals_total", "reason", REFUS[k], m->refus[k]);
	}
	famille(&t, "caster_http_error_responses_total", "counter", "HTTP error responses sent, by status code.");
	for (size_t k = 0; k < MX_CODES; k++) {
		char c[16];
		if (k < MX_CODES - 1) {
			(void)snprintf(c, sizeof c, "%d", CODES[k]);
		} else {
			memcpy(c, "other", 6);
		}
		etiquetee(&t, "caster_http_error_responses_total", "code", c, m->erreurs_http[k]);
	}
	famille(&t, "caster_bans_total", "counter", "Addresses banned after repeated authentication failures.");
	simple(&t, "caster_bans_total", m->bans);
	famille(&t, "caster_ban_tracked_addresses", "gauge", "Addresses tracked by the ban table.");
	simple(&t, "caster_ban_tracked_addresses", e->bans_suivis);
	famille(&t, "caster_quota_tracked_addresses", "gauge", "Addresses with open connections, counted for quotas.");
	simple(&t, "caster_quota_tracked_addresses", e->quotas_suivis);
	famille(&t, "caster_max_clients", "gauge", "Connection limit in force (0: none).");
	simple(&t, "caster_max_clients", e->max_clients);
	famille(&t, "caster_alerts_total", "counter", "Alert cases, by reason.");
	for (size_t k = 0; k < MX_ALERTES; k++) {
		etiquetee(&t, "caster_alerts_total", "reason", ALERTES[k], m->alertes[k]);
	}
	famille(&t, "caster_near_switches_total", "counter", "Rovers of a virtual mountpoint moved to another base, by reason.");
	for (size_t k = 0; k < MX_BASCULES; k++) {
		etiquetee(&t, "caster_near_switches_total", "reason", BASCULES[k], m->bascules[k]);
	}
	famille(&t, "caster_config_reloads_total", "counter", "Configuration reloads accepted.");
	simple(&t, "caster_config_reloads_total", e->rechargements);
	famille(&t, "caster_events_enabled", "gauge", "1 if the events module is enabled.");
	simple(&t, "caster_events_enabled", e->evt_actif ? 1 : 0);
	famille(&t, "caster_events_socket_connected", "gauge", "1 if the events socket is connected.");
	simple(&t, "caster_events_socket_connected", e->evt_connectee ? 1 : 0);
	famille(&t, "caster_events_sent_total", "counter", "Events written to the events socket.");
	simple(&t, "caster_events_sent_total", e->evt_envoyes);
	famille(&t, "caster_events_dropped_total", "counter", "Events dropped.");
	simple(&t, "caster_events_dropped_total", e->evt_jetes);
	famille(&t, "caster_gelf_sent_total", "counter", "Events sent as GELF datagrams.");
	simple(&t, "caster_gelf_sent_total", e->gelf_envoyes);
	famille(&t, "caster_gelf_dropped_total", "counter", "GELF messages dropped.");
	simple(&t, "caster_gelf_dropped_total", e->gelf_jetes);
	famille(&t, "caster_history_lines_total", "counter", "Lines written to the connection history (CSV).");
	simple(&t, "caster_history_lines_total", m->historique_lignes);
	famille(&t, "caster_history_errors_total", "counter", "Connection history lines lost (file or memory error).");
	simple(&t, "caster_history_errors_total", m->historique_erreurs);

	// § 3.4, ajouts du bilan de l'étape 7.
	famille(&t, "caster_connections_accepted_total", "counter",
		"Connections accepted by the listeners, before any check.");
	simple(&t, "caster_connections_accepted_total", m->acceptees);
	famille(&t, "caster_banned_connections_total", "counter",
		"Connections from banned addresses, closed without a response.");
	simple(&t, "caster_banned_connections_total", m->bannies);
	famille(&t, "caster_events_dropped_by_reason_total", "counter", "Events dropped, by reason.");
	for (size_t k = 0; k < MX_JETS; k++) {
		etiquetee(&t, "caster_events_dropped_by_reason_total", "reason", JETS[k], e->evt_jetes_raison[k]);
	}
	famille(&t, "caster_events_socket_queued_bytes", "gauge",
		"Bytes waiting in the kernel send queue of the events socket.");
	simple(&t, "caster_events_socket_queued_bytes", e->evt_en_attente);
	famille(&t, "caster_relay_refusals_total", "counter", "Upstream relay attempts refused by the upstream caster, by reason.");
	for (size_t k = 0; k < MX_REFUS_AMONT; k++) {
		etiquetee(&t, "caster_relay_refusals_total", "reason", REFUS_AMONT[k], m->refus_amont[k]);
	}
	famille(&t, "caster_clickhouse_enabled", "gauge", "1 if events are written to ClickHouse.");
	simple(&t, "caster_clickhouse_enabled", e->ch_actif ? 1 : 0);
	famille(&t, "caster_clickhouse_up", "gauge", "1 if the last ClickHouse request succeeded.");
	simple(&t, "caster_clickhouse_up", e->ch_joignable ? 1 : 0);
	famille(&t, "caster_clickhouse_queue_events", "gauge", "Events waiting to be written to ClickHouse.");
	simple(&t, "caster_clickhouse_queue_events", e->ch_file);
	famille(&t, "caster_clickhouse_inserted_total", "counter", "Events written to ClickHouse.");
	simple(&t, "caster_clickhouse_inserted_total", e->ch_inseres);
	famille(&t, "caster_clickhouse_dropped_total", "counter",
		"Events dropped before reaching ClickHouse (queue full, batch rejected or abandoned).");
	simple(&t, "caster_clickhouse_dropped_total", e->ch_jetes);
	famille(&t, "caster_clickhouse_failures_total", "counter", "ClickHouse requests that failed.");
	simple(&t, "caster_clickhouse_failures_total", e->ch_echecs);
	famille(&t, "caster_clickhouse_abandoned_total", "counter",
		"Events dropped because their batch failed clickhouse_max_attempts times (also in dropped_total).");
	simple(&t, "caster_clickhouse_abandoned_total", e->ch_abandons);
	famille(&t, "caster_clickhouse_partitions_dropped_total", "counter",
		"Day partitions dropped because the table was over clickhouse_max_mb.");
	simple(&t, "caster_clickhouse_partitions_dropped_total", e->ch_partitions);
	famille(&t, "caster_wasm_modules", "gauge", "WebAssembly modules configured, by hook and state (loaded, absent or set aside).");
	for (size_t k = 0; k < MX_WASM_CROCHETS; k++) {
		ecrire(&t, "caster_wasm_modules{hook=\"%s\",state=\"actif\"} %" PRIu64 "\n", WASM_CROCHETS_NOMS[k],
		       e->wasm_actifs[k]);
		ecrire(&t, "caster_wasm_modules{hook=\"%s\",state=\"absent\"} %" PRIu64 "\n", WASM_CROCHETS_NOMS[k],
		       e->wasm_absents[k]);
		ecrire(&t, "caster_wasm_modules{hook=\"%s\",state=\"mis_de_cote\"} %" PRIu64 "\n", WASM_CROCHETS_NOMS[k],
		       e->wasm_ecartes[k]);
	}
	famille(&t, "caster_wasm_calls_total", "counter", "Calls of WebAssembly modules, by hook.");
	for (size_t k = 0; k < MX_WASM_CROCHETS; k++) {
		etiquetee(&t, "caster_wasm_calls_total", "hook", WASM_CROCHETS_NOMS[k], m->wasm_appels[k]);
	}
	famille(&t, "caster_wasm_errors_total", "counter",
		"WebAssembly module errors (the core decision is kept), by hook and reason.");
	for (size_t k = 0; k < MX_WASM_CROCHETS; k++) {
		for (size_t r = 0; r < MX_WASM_ERREURS; r++) {
			ecrire(&t, "caster_wasm_errors_total{hook=\"%s\",reason=\"%s\"} %" PRIu64 "\n",
			       WASM_CROCHETS_NOMS[k], WASM_ERREURS_NOMS[r], m->wasm_erreurs[k][r]);
		}
	}
	famille(&t, "caster_wasm_filter_frames_total", "counter", "RTCM frames seen by WebAssembly filters, by result.");
	for (size_t k = 0; k < MX_WASM_TRAMES; k++) {
		etiquetee(&t, "caster_wasm_filter_frames_total", "result", WASM_TRAMES_NOMS[k], m->wasm_trames[k]);
	}

	famille(&t, "caster_config_revision", "gauge", "Configuration revision given by the hub, in force (0: none).");
	simple(&t, "caster_config_revision", e->revision_hub);
	famille(&t, "caster_config_modified_locally", "gauge",
		"1 if the configuration was reloaded outside the hub since the hub revision in force.");
	simple(&t, "caster_config_modified_locally", e->modifie_localement ? 1 : 0);

	if (t.echec || t.d == nullptr) {
		free(t.d);
		return false;
	}
	// Capacité ramenée à la taille (voir src/admin/virtuels.c).
	char *juste = realloc(t.d, t.n + 1);
	*sortie = juste != nullptr ? juste : t.d;
	*longueur = t.n;
	return true;
}
