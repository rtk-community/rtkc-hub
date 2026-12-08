// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Client ClickHouse (docs/extensions/clickhouse.md) : client HTTP de libevent (evhttp), une seule
// requête à la fois sur une connexion gardée ouverte, noms résolus par evdns (sans attente).
// Tout se passe dans la boucle du service, par des rappels : rien n'attend jamais le serveur.
// Requêtes : CREATE TABLE (au démarrage), SELECT de la durée de vie de la table et ALTER TABLE …
// MODIFY TTL ou REMOVE TTL (au démarrage et quand clickhouse_ttl_days change au rechargement),
// INSERT (lots), SELECT de la taille de la table et DROP PARTITION (contrôle de taille, au
// démarrage puis toutes les heures).

#define _POSIX_C_SOURCE 200809L

#include "stats/clickhouse.h"

#include <arpa/inet.h>
#include <event2/buffer.h>
#include <event2/dns.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "journal/journal.h"
#include "stats/lot.h"

enum {
	AVIS_ESPACE_S = 60, // une ligne « file pleine » par minute au plus
	EXTRAIT = 160,      // octets d'une réponse d'erreur recopiés au journal
	SQL_JETER_MAX = 3 * CH_NOM_MAX + CH_PARTITION_MAX + 64,
	SQL_TTL_MAX = 2 * CH_NOM_MAX + 128,
};

static const char PARAMETRES[] = "&input_format_skip_unknown_fields=1&date_time_input_format=best_effort";
static const char JETON[] = "&insert_deduplication_token=";

enum tache { T_AUCUNE, T_CREER, T_TTL_LIRE, T_TTL_ECRIRE, T_INSERT, T_PARTS, T_JETER };

struct clickhouse {
	struct event_base *base;
	struct evdns_base *dns; // nul quand l'hôte est une adresse
	struct evhttp_connection *cnx;
	struct event *minuterie; // prochain envoi, ou fin de l'attente avant un nouvel essai
	struct event *delai;     // délai total de la requête en vol
	struct event *horaire;   // contrôle de taille, et reprise d'un contrôle de durée de vie en échec
	struct evhttp_request *req; // requête en vol (nul sinon)
	enum tache tache;
	char hote[CH_HOTE_MAX + 9]; // en-tête Host : « nom:port » ou « [v6]:port »
	char nom_base[CH_NOM_MAX + 1];
	char nom_table[CH_NOM_MAX + 1];
	char *uri_insert; // sans jeton
	size_t uri_taille;
	char *uri_lot;    // avec le jeton du lot en cours
	char *chemin;
	char *sql_parts;
	char *sql_ttl_lire;
	char utilisateur[CH_UTILISATEUR_MAX + 1];
	char mot_de_passe[CH_MOT_DE_PASSE_MAX + 1];
	char instance[17]; // tirée au hasard : jeton des lots dont les événements n'ont pas de `seq`
	char jeter_envoye[CH_PARTITION_MAX + 1]; // partition du DROP en vol (les choix peuvent être
						 // abandonnés pendant qu'il attend sa réponse)
	uint64_t lots_formes;
	struct ch_file file;
	size_t lot_max;
	int64_t intervalle_ms;
	int64_t delai_s;
	uint32_t essais_max;
	uint64_t plafond; // octets ; 0 : pas de contrôle de taille
	uint64_t plafond_envoye; // plafond en vigueur à l'envoi du SELECT de system.parts
	int64_t ttl_jours; // durée de vie voulue ; 0 : aucune
	int64_t ttl_envoye; // durée de l'ALTER TABLE … TTL en vol (0 : REMOVE TTL)
	bool ttl_du;       // lecture de la durée de vie de la table à faire
	bool ttl_ecrire;   // ALTER TABLE … TTL à faire (`ttl_action`)
	bool ttl_revoir;   // dernier contrôle de durée de vie en échec : repris à l'heure suivante
	enum ch_ttl_action ttl_action;
	bool table_prete;  // CREATE TABLE fait (ou refusé par le serveur : table supposée là)
	bool en_vol;       // une requête attend sa réponse
	bool en_attente;   // attente avant un nouvel essai
	bool menage_du;    // contrôle de taille à faire
	int64_t attente_ms;
	char *lot;         // lot envoyé ou à réessayer (lignes JSONEachRow)
	size_t lot_n;
	size_t lot_nb;
	uint32_t essais;   // essais du lot en cours
	struct ch_partition a_jeter[CH_JETER_MAX];
	size_t a_jeter_nb;
	size_t a_jeter_k;
	uint64_t inseres;
	uint64_t jetes_lots; // événements de lots refusés par le serveur ou abandonnés
	uint64_t abandons;   // dont : lots abandonnés après `essais_max` essais
	uint64_t partitions_jetees;
	uint64_t echecs;
	uint64_t echecs_suite; // échecs depuis la dernière réussite
	bool joignable;
	time_t dernier_avis_plein;
	uint64_t jetes_dits;
};

[[nodiscard]] static time_t secondes(void)
{
	struct timespec t;
	return clock_gettime(CLOCK_MONOTONIC, &t) == 0 ? t.tv_sec : 0;
}

// Jour UTC courant, AAAAMMJJ (0 si l'horloge est illisible : rien n'est alors jeté).
[[nodiscard]] static uint32_t aujourdhui(void)
{
	time_t t = time(nullptr);
	struct tm j;
	if (t == (time_t)-1 || gmtime_r(&t, &j) == nullptr) {
		return 0;
	}
	return (uint32_t)(j.tm_year + 1900) * 10000U + (uint32_t)(j.tm_mon + 1) * 100U + (uint32_t)j.tm_mday;
}

static void armer_evt(struct event *e, int64_t ms)
{
	struct timeval tv = {.tv_sec = (time_t)(ms / 1000), .tv_usec = (suseconds_t)(ms % 1000) * 1000};
	if (evtimer_add(e, &tv) != 0) {
		journal_ecrire(NIVEAU_ERR, "ClickHouse: can't arm the timer");
	}
}

static void armer(struct clickhouse *c, int64_t ms)
{
	armer_evt(c->minuterie, ms);
}

[[nodiscard]] static bool menage_a_faire(const struct clickhouse *c)
{
	return c->ttl_du || c->ttl_ecrire || c->menage_du || c->a_jeter_k < c->a_jeter_nb;
}

// Après un ajout ou une réponse : un lot part tout de suite s'il est plein, sinon au plus tard
// `intervalle_ms` plus tard ; les contrôles de durée de vie et de taille passent avant.
static void planifier(struct clickhouse *c)
{
	if (c->en_vol || c->en_attente || !c->table_prete) {
		return; // la réponse, ou la fin de l'attente, replanifie
	}
	if (menage_a_faire(c) || c->lot != nullptr || c->file.nb >= c->lot_max) {
		armer(c, 0);
	} else if (c->file.nb > 0 && !evtimer_pending(c->minuterie, nullptr)) {
		armer(c, c->intervalle_ms);
	}
}

static void echec(struct clickhouse *c, const char *quoi, int code, const char *extrait)
{
	c->echecs++;
	c->echecs_suite++;
	c->joignable = false;
	c->attente_ms = c->attente_ms == 0 ? CH_ATTENTE_MIN_MS : c->attente_ms * 2;
	if (c->attente_ms > CH_ATTENTE_MAX_MS) {
		c->attente_ms = CH_ATTENTE_MAX_MS;
	}
	if (c->echecs_suite == 1) {
		if (code == 0) {
			journal_ecrire(NIVEAU_WARNING, "ClickHouse: %s failed (no response), retrying with backoff", quoi);
		} else {
			journal_ecrire(NIVEAU_WARNING, "ClickHouse: %s failed (HTTP %d: %s), retrying with backoff", quoi, code,
				       extrait);
		}
	}
	c->en_attente = true;
	armer(c, c->attente_ms);
}

static void reussite(struct clickhouse *c)
{
	if (c->echecs_suite > 0) {
		journal_ecrire(NIVEAU_NOTICE, "ClickHouse: reachable again after %llu failed attempt(s)",
			       (unsigned long long)c->echecs_suite);
	}
	c->echecs_suite = 0;
	c->attente_ms = 0;
	c->joignable = true;
}

// Le mot de passe a été copié par evhttp dans les en-têtes de la requête : effacé avant que
// libevent ne libère la requête (ses autres copies, dans les tampons d'envoi, ne sont pas
// atteignables : limite écrite au § 6 de docs/extensions/clickhouse.md).
static void effacer_secret(struct evhttp_request *req)
{
	struct evkeyvalq *t = evhttp_request_get_output_headers(req);
	for (struct evkeyval *h = t != nullptr ? t->tqh_first : nullptr; h != nullptr; h = h->next.tqe_next) {
		if (h->key != nullptr && h->value != nullptr && evutil_ascii_strcasecmp(h->key, "X-ClickHouse-Key") == 0) {
			OPENSSL_cleanse(h->value, strlen(h->value));
		}
	}
}

static void lire_extrait(struct evhttp_request *req, char *extrait, size_t taille)
{
	extrait[0] = '\0';
	struct evbuffer *b = evhttp_request_get_input_buffer(req);
	if (b == nullptr) {
		return;
	}
	char t[EXTRAIT];
	ev_ssize_t n = evbuffer_copyout(b, t, sizeof t);
	ch_extrait(t, n > 0 ? (size_t)n : 0, extrait, taille);
}

static void vider_lot(struct clickhouse *c)
{
	free(c->lot);
	c->lot = nullptr;
	c->lot_n = 0;
	c->lot_nb = 0;
	c->essais = 0;
}

static void fin_insert(struct clickhouse *c, int code, const char *extrait)
{
	if (code >= 200 && code <= 299) {
		c->inseres += c->lot_nb;
		vider_lot(c);
		reussite(c);
		planifier(c);
		return;
	}
	c->essais++;
	if (code == 400 || code == 413) {
		// Lot refusé par le serveur : il le serait encore. Jeté et compté, la suite continue.
		journal_ecrire(NIVEAU_WARNING, "ClickHouse: batch of %zu event(s) rejected (HTTP %d: %s), dropped",
			       c->lot_nb, code, extrait);
		c->jetes_lots += c->lot_nb;
		vider_lot(c);
	} else if (c->essais >= c->essais_max) {
		// Essais épuisés (serveur arrêté, délai dépassé, réponse trop longue…) : la file ne reste
		// pas bloquée derrière un lot qui ne passe pas.
		journal_ecrire(NIVEAU_WARNING, "ClickHouse: batch of %zu event(s) dropped after %u failed attempt(s)",
			       c->lot_nb, (unsigned int)c->essais);
		c->jetes_lots += c->lot_nb;
		c->abandons += c->lot_nb;
		vider_lot(c);
	}
	echec(c, "INSERT", code, extrait);
}

static void fin_parts(struct clickhouse *c, int code, const char *extrait, const char *corps, size_t n)
{
	if (code < 200 || code > 299) {
		if (code == 0) {
			journal_ecrire(NIVEAU_WARNING, "ClickHouse: size check failed (no response), next check in an hour");
		} else {
			journal_ecrire(NIVEAU_WARNING, "ClickHouse: size check failed (HTTP %d: %s), next check in an hour",
				       code, extrait);
		}
		return;
	}
	if (c->plafond == 0 || c->plafond != c->plafond_envoye) {
		// Plafond changé au rechargement pendant le SELECT : rien n'est décidé sur une réponse
		// lue pour l'ancien. Un nouveau contrôle est déjà prévu si le nouveau n'est pas 0.
		return;
	}
	size_t nb;
	uint64_t total;
	uint64_t apres;
	if (!ch_menage_choisir(corps, n, c->plafond, aujourdhui(), c->a_jeter, CH_JETER_MAX, &nb, &total, &apres)) {
		journal_ecrire(NIVEAU_WARNING, "ClickHouse: size check failed (unreadable answer), next check in an hour");
		return;
	}
	c->a_jeter_nb = nb;
	c->a_jeter_k = 0;
	if (nb > 0) {
		journal_ecrire(NIVEAU_INFO,
			       "ClickHouse: table uses %llu MiB, over the %llu MiB cap: dropping %zu oldest day partition(s), "
			       "%s to %s",
			       (unsigned long long)(total >> 20), (unsigned long long)(c->plafond >> 20), nb, c->a_jeter[0].id,
			       c->a_jeter[nb - 1].id);
	} else if (total > c->plafond) {
		journal_ecrire(NIVEAU_WARNING,
			       "ClickHouse: table uses %llu MiB, over the %llu MiB cap, but no older day partition is left",
			       (unsigned long long)(total >> 20), (unsigned long long)(c->plafond >> 20));
	}
}

static void dire_echec_controle(const char *quoi, int code, const char *extrait)
{
	if (code == 0) {
		journal_ecrire(NIVEAU_WARNING, "ClickHouse: %s failed (no response), next check in an hour", quoi);
	} else {
		journal_ecrire(NIVEAU_WARNING, "ClickHouse: %s failed (HTTP %d: %s), next check in an hour", quoi, code,
			       extrait);
	}
}

// Réponse du SELECT de la durée de vie : rien à faire, ou un ALTER TABLE à envoyer.
static void fin_ttl_lire(struct clickhouse *c, int code, const char *extrait, const char *corps, size_t n)
{
	if (code < 200 || code > 299) {
		dire_echec_controle("TTL check", code, extrait);
		c->ttl_revoir = true;
		return;
	}
	enum ch_ttl_action a;
	if (!ch_ttl_comparer(corps, n, c->ttl_jours, &a)) {
		journal_ecrire(NIVEAU_WARNING, "ClickHouse: TTL check failed (unreadable answer), next check in an hour");
		c->ttl_revoir = true;
		return;
	}
	c->ttl_ecrire = a != CH_TTL_GARDER;
	c->ttl_action = a;
}

static void fin_ttl_ecrire(struct clickhouse *c, int code, const char *extrait)
{
	if (code < 200 || code > 299) {
		dire_echec_controle("ALTER TABLE TTL", code, extrait);
		c->ttl_revoir = true;
		return;
	}
	if (c->ttl_envoye == 0) {
		journal_ecrire(NIVEAU_INFO, "ClickHouse: table TTL removed, rows are no longer deleted by age");
	} else {
		journal_ecrire(NIVEAU_INFO, "ClickHouse: table TTL set to %lld day(s)", (long long)c->ttl_envoye);
	}
}

static void fin_jeter(struct clickhouse *c, int code, const char *extrait)
{
	if (code >= 200 && code <= 299) {
		c->partitions_jetees++;
		if (c->a_jeter_k < c->a_jeter_nb) {
			c->a_jeter_k++; // sinon : choix abandonnés pendant le DROP (plafond changé)
		}
		return;
	}
	journal_ecrire(NIVEAU_WARNING, "ClickHouse: DROP PARTITION %s failed (HTTP %d: %s), next check in an hour",
		       c->jeter_envoye, code, extrait);
	c->a_jeter_k = c->a_jeter_nb;
}

// Fin d'une requête : réponse (`code` 100-599), ou rien (`code` 0 : connexion refusée, délai,
// réponse illisible ou trop longue, requête qui n'a pas pu partir). Chaque fin compte pour un essai.
static void conclure(struct clickhouse *c, int code, const char *extrait, const char *corps, size_t n)
{
	enum tache t = c->tache;
	c->tache = T_AUCUNE;
	switch (t) {
	case T_CREER:
		if (code == 0) {
			echec(c, "CREATE TABLE", 0, "");
			return;
		}
		// Une réponse, même un refus (droits sans CREATE, table créée par l'exploitant) : les
		// INSERT commencent ; s'ils échouent, ils le disent.
		if (code < 200 || code > 299) {
			journal_ecrire(NIVEAU_WARNING, "ClickHouse: CREATE TABLE refused (HTTP %d: %s), inserting anyway",
				       code, extrait);
		}
		c->table_prete = true;
		c->ttl_du = true; // une table déjà là garde sa durée de vie : relue, corrigée s'il le faut
		c->menage_du = c->plafond > 0;
		reussite(c);
		break;
	case T_TTL_LIRE:
		fin_ttl_lire(c, code, extrait, corps, n);
		break;
	case T_TTL_ECRIRE:
		fin_ttl_ecrire(c, code, extrait);
		break;
	case T_INSERT:
		fin_insert(c, code, extrait);
		return;
	case T_PARTS:
		fin_parts(c, code, extrait, corps, n);
		break;
	case T_JETER:
		fin_jeter(c, code, extrait);
		break;
	case T_AUCUNE:
		break;
	}
	planifier(c);
}

static void fin_cb(struct evhttp_request *req, void *arg)
{
	struct clickhouse *c = arg;
	if (!c->en_vol) {
		return; // ne devrait pas arriver
	}
	c->en_vol = false;
	c->req = nullptr;
	evtimer_del(c->delai);
	int code = req != nullptr ? evhttp_request_get_response_code(req) : 0;
	char extrait[EXTRAIT + 1] = "";
	char *corps = nullptr;
	size_t n = 0;
	if (req != nullptr) {
		effacer_secret(req);
		if (code < 200 || code > 299) {
			lire_extrait(req, extrait, sizeof extrait);
		} else if (c->tache == T_PARTS || c->tache == T_TTL_LIRE) {
			// Réponse du SELECT, bornée par evhttp (CH_REPONSE_MAX).
			struct evbuffer *b = evhttp_request_get_input_buffer(req);
			n = b != nullptr ? evbuffer_get_length(b) : 0;
			corps = malloc(n + 1);
			if (corps == nullptr || (n > 0 && evbuffer_copyout(b, corps, n) != (ev_ssize_t)n)) {
				free(corps);
				corps = nullptr;
				n = 0;
				code = 0;
			}
		}
	}
	conclure(c, code, extrait, corps, n);
	free(corps);
}

// Délai total dépassé : la requête est annulée (sans rappel ; libevent la libère et remet la
// connexion à zéro) et compte pour un essai sans réponse.
static void delai_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct clickhouse *c = arg;
	if (!c->en_vol || c->req == nullptr) {
		return;
	}
	struct evhttp_request *req = c->req;
	c->req = nullptr;
	c->en_vol = false;
	effacer_secret(req);
	evhttp_cancel_request(req);
	conclure(c, 0, "", nullptr, 0);
}

// Envoie une requête POST. Si elle ne peut pas partir, l'échec est traité ici (un essai).
static void envoyer(struct clickhouse *c, enum tache t, const char *uri, const char *corps, size_t n)
{
	c->tache = t;
	struct evhttp_request *req = evhttp_request_new(fin_cb, c);
	if (req == nullptr) {
		conclure(c, 0, "", nullptr, 0);
		return;
	}
	struct evkeyvalq *h = evhttp_request_get_output_headers(req);
	struct evbuffer *b = evhttp_request_get_output_buffer(req);
	bool ok = evhttp_add_header(h, "Host", c->hote) == 0 &&
		  evhttp_add_header(h, "Content-Type", "text/plain; charset=utf-8") == 0 &&
		  (c->utilisateur[0] == '\0' || evhttp_add_header(h, "X-ClickHouse-User", c->utilisateur) == 0) &&
		  (c->mot_de_passe[0] == '\0' || evhttp_add_header(h, "X-ClickHouse-Key", c->mot_de_passe) == 0) &&
		  evbuffer_add(b, corps, n) == 0;
	if (!ok) {
		effacer_secret(req);
		evhttp_request_free(req);
		conclure(c, 0, "", nullptr, 0);
		return;
	}
	c->en_vol = true;
	c->req = req;
	armer_evt(c->delai, c->delai_s * 1000);
	if (evhttp_make_request(c->cnx, req, EVHTTP_REQ_POST, uri) != 0) {
		// libevent 2.1 (event2/http.h, evhttp_make_request) : « On failure, the request object is
		// no longer valid as it has been freed ». Elle ne doit plus être touchée, ni libérée ni
		// effacée (limite écrite au § 6). Sa fin a pu être appelée.
		if (c->en_vol) {
			c->en_vol = false;
			c->req = nullptr;
			evtimer_del(c->delai);
			conclure(c, 0, "", nullptr, 0);
		}
	}
}

static void dire_jetes(struct clickhouse *c)
{
	uint64_t jetes = c->file.jetes + c->jetes_lots;
	time_t t = secondes();
	if (jetes > c->jetes_dits && (c->dernier_avis_plein == 0 || t - c->dernier_avis_plein >= AVIS_ESPACE_S)) {
		journal_ecrire(NIVEAU_WARNING, "ClickHouse: %llu event(s) dropped so far (queue of %zu full, oldest dropped)",
			       (unsigned long long)jetes, c->file.max);
		c->dernier_avis_plein = t;
		c->jetes_dits = jetes;
	}
}

// Nouveau lot : son jeton de déduplication (gardé pour tous ses essais) et son adresse.
[[nodiscard]] static bool preparer_lot(struct clickhouse *c)
{
	char jeton[CH_JETON_MAX + 1];
	c->lots_formes++;
	if (!ch_lot_jeton(c->lot, c->lot_n, jeton, sizeof jeton)) {
		int l = snprintf(jeton, sizeof jeton, "c%s-%llu", c->instance, (unsigned long long)c->lots_formes);
		if (l < 0 || (size_t)l >= sizeof jeton) {
			return false;
		}
	}
	size_t taille = c->uri_taille + sizeof JETON + CH_JETON_MAX;
	int l = snprintf(c->uri_lot, taille, "%s%s%s", c->uri_insert, JETON, jeton);
	return l > 0 && (size_t)l < taille;
}

static void minuterie_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct clickhouse *c = arg;
	c->en_attente = false;
	if (c->en_vol) {
		return;
	}
	if (!c->table_prete) {
		char *sql = ch_sql_creer(c->nom_base, c->nom_table, c->ttl_jours);
		if (sql == nullptr) {
			c->tache = T_CREER; // mémoire : échec, nouvel essai après l'attente
			conclure(c, 0, "", nullptr, 0);
			return;
		}
		envoyer(c, T_CREER, c->chemin, sql, strlen(sql));
		free(sql); // copié par envoyer
		return;
	}
	if (c->ttl_ecrire) {
		c->ttl_ecrire = false;
		char sql[SQL_TTL_MAX];
		c->ttl_envoye = c->ttl_action == CH_TTL_RETIRER ? 0 : c->ttl_jours;
		if (!ch_sql_ttl(c->nom_base, c->nom_table, c->ttl_envoye, sql, sizeof sql)) {
			planifier(c); // ne devrait pas arriver : noms et durée vérifiés à la création
			return;
		}
		envoyer(c, T_TTL_ECRIRE, c->chemin, sql, strlen(sql));
		return;
	}
	if (c->ttl_du) {
		c->ttl_du = false;
		envoyer(c, T_TTL_LIRE, c->chemin, c->sql_ttl_lire, strlen(c->sql_ttl_lire));
		return;
	}
	if (c->a_jeter_k < c->a_jeter_nb) {
		char sql[SQL_JETER_MAX];
		if (!ch_sql_jeter(c->nom_base, c->nom_table, c->a_jeter[c->a_jeter_k].id, sql, sizeof sql)) {
			c->a_jeter_k = c->a_jeter_nb; // ne devrait pas arriver : identifiant vérifié à la lecture
			planifier(c);
			return;
		}
		memcpy(c->jeter_envoye, c->a_jeter[c->a_jeter_k].id, sizeof c->jeter_envoye);
		envoyer(c, T_JETER, c->chemin, sql, strlen(sql));
		return;
	}
	if (c->menage_du) {
		c->menage_du = false;
		c->plafond_envoye = c->plafond;
		envoyer(c, T_PARTS, c->chemin, c->sql_parts, strlen(c->sql_parts));
		return;
	}
	dire_jetes(c);
	if (c->lot == nullptr) {
		if (!ch_lot_former(&c->file, c->lot_max, CH_LOT_OCTETS_MAX, &c->lot, &c->lot_n, &c->lot_nb)) {
			journal_ecrire(NIVEAU_ERR, "ClickHouse: out of memory, batch delayed");
			c->en_attente = true;
			armer(c, CH_ATTENTE_MIN_MS);
			return;
		}
		if (c->lot == nullptr) {
			return; // file vide
		}
		c->essais = 0;
		if (!preparer_lot(c)) {
			journal_ecrire(NIVEAU_ERR, "ClickHouse: batch address too long, batch of %zu event(s) dropped",
				       c->lot_nb);
			c->jetes_lots += c->lot_nb;
			vider_lot(c);
			planifier(c);
			return;
		}
	}
	envoyer(c, T_INSERT, c->uri_lot, c->lot, c->lot_n);
}

static void horaire_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct clickhouse *c = arg;
	if (!c->table_prete || menage_a_faire(c)) {
		return;
	}
	c->ttl_du = c->ttl_revoir;
	c->ttl_revoir = false;
	c->menage_du = c->plafond > 0;
	planifier(c);
}

[[nodiscard]] static bool reglage_valide(int64_t ttl_jours, int64_t plafond_mo)
{
	return ttl_jours >= 0 && ttl_jours <= CH_TTL_MAX_JOURS && plafond_mo >= 0 && plafond_mo <= CH_PLAFOND_MAX_MO;
}

[[nodiscard]] bool clickhouse_regler(struct clickhouse *c, int64_t ttl_jours, int64_t plafond_mo)
{
	if (c == nullptr || !reglage_valide(ttl_jours, plafond_mo)) {
		return false;
	}
	if (ttl_jours != c->ttl_jours) {
		c->ttl_jours = ttl_jours;
		// Relue puis corrigée ; un ALTER décidé pour l'ancienne valeur n'est pas envoyé. Avant
		// la création de la table, le CREATE TABLE prend la nouvelle valeur.
		c->ttl_ecrire = false;
		c->ttl_revoir = false;
		c->ttl_du = c->table_prete;
	}
	uint64_t plafond = (uint64_t)plafond_mo << 20;
	if (plafond != c->plafond) {
		c->plafond = plafond;
		c->menage_du = plafond > 0 && c->table_prete; // contrôle tout de suite avec le nouveau plafond
		c->a_jeter_k = c->a_jeter_nb; // suppressions décidées avec l'ancien plafond : abandonnées
	}
	planifier(c);
	return true;
}

[[nodiscard]] struct clickhouse *clickhouse_creer(struct event_base *base, const struct clickhouse_reglage *r,
						  struct erreur *err)
{
	erreur_effacer(err);
	struct ch_url u;
	if (!ch_url_lire(r->url, &u, err)) {
		return nullptr;
	}
	if (!ch_nom_valide(r->base) || !ch_nom_valide(r->table)) {
		erreur_fixer(err, 0, "nom de base ou de table refusé");
		return nullptr;
	}
	if (r->file_max == 0) {
		erreur_fixer(err, 0, "taille de file nulle");
		return nullptr;
	}
	if (!reglage_valide(r->ttl_jours, r->plafond_mo)) {
		erreur_fixer(err, 0, "durée de vie ou plafond de taille hors des bornes");
		return nullptr;
	}
	if (r->lot_max == 0 || r->intervalle_ms < 0 || r->delai_s < 1 || r->essais_max == 0 ||
	    (r->utilisateur != nullptr && !ch_utilisateur_valide(r->utilisateur)) ||
	    (r->mot_de_passe != nullptr && strlen(r->mot_de_passe) > CH_MOT_DE_PASSE_MAX)) {
		erreur_fixer(err, 0, "réglage refusé");
		return nullptr;
	}
	struct clickhouse *c = calloc(1, sizeof *c);
	if (c == nullptr) {
		erreur_fixer(err, 0, "mémoire épuisée");
		return nullptr;
	}
	c->base = base;
	c->lot_max = r->lot_max;
	c->intervalle_ms = r->intervalle_ms;
	c->delai_s = r->delai_s;
	c->essais_max = r->essais_max;
	c->plafond = (uint64_t)r->plafond_mo << 20;
	c->ttl_jours = r->ttl_jours;
	(void)snprintf(c->nom_base, sizeof c->nom_base, "%s", r->base);
	(void)snprintf(c->nom_table, sizeof c->nom_table, "%s", r->table);
	if (r->utilisateur != nullptr) {
		(void)snprintf(c->utilisateur, sizeof c->utilisateur, "%s", r->utilisateur);
	}
	if (r->mot_de_passe != nullptr) {
		memcpy(c->mot_de_passe, r->mot_de_passe, strlen(r->mot_de_passe) + 1);
	}
	if (u.ipv6) {
		(void)snprintf(c->hote, sizeof c->hote, "[%s]:%u", u.hote, (unsigned int)u.port);
	} else {
		(void)snprintf(c->hote, sizeof c->hote, "%s:%u", u.hote, (unsigned int)u.port);
	}
	unsigned char alea[8];
	if (RAND_bytes(alea, (int)sizeof alea) != 1) {
		erreur_fixer(err, 0, "aléa indisponible");
		clickhouse_liberer(c);
		return nullptr;
	}
	for (size_t k = 0; k < sizeof alea; k++) {
		(void)snprintf(c->instance + 2 * k, 3, "%02x", (unsigned int)alea[k]);
	}
	char sql[2 * CH_NOM_MAX + 64];
	char code[3 * sizeof sql + 1];
	c->uri_taille = strlen(u.chemin) + sizeof "?query=" + sizeof code + sizeof PARAMETRES;
	c->uri_insert = malloc(c->uri_taille);
	c->uri_lot = malloc(c->uri_taille + sizeof JETON + CH_JETON_MAX);
	c->chemin = strdup(u.chemin);
	c->sql_parts = ch_sql_parts(r->base, r->table);
	c->sql_ttl_lire = ch_sql_ttl_lire(r->base, r->table);
	if (c->uri_insert == nullptr || c->uri_lot == nullptr || c->chemin == nullptr || c->sql_parts == nullptr ||
	    c->sql_ttl_lire == nullptr || !ch_file_init(&c->file, r->file_max)) {
		// Noms, durée de vie et taille de file déjà vérifiés : seule la mémoire peut manquer ici.
		erreur_fixer(err, 0, "mémoire épuisée");
		clickhouse_liberer(c);
		return nullptr;
	}
	int l = -1;
	if (ch_sql_insert(r->base, r->table, sql, sizeof sql) && ch_url_coder(sql, code, sizeof code)) {
		l = snprintf(c->uri_insert, c->uri_taille, "%s?query=%s%s", u.chemin, code, PARAMETRES);
	}
	if (l <= 0 || (size_t)l >= c->uri_taille) {
		erreur_fixer(err, 0, "texte de l'INSERT trop long");
		clickhouse_liberer(c);
		return nullptr;
	}
	unsigned char octets[16];
	bool adresse = u.ipv6 || inet_pton(AF_INET, u.hote, octets) == 1;
	if (!adresse) {
		// Nom d'hôte : résolu par evdns, dans la boucle, sans attente (getaddrinfo bloquerait).
		c->dns = evdns_base_new(base, EVDNS_BASE_INITIALIZE_NAMESERVERS);
		if (c->dns == nullptr) {
			erreur_fixer(err, 0, "résolution de noms impossible à préparer (une adresse IP peut être donnée)");
			clickhouse_liberer(c);
			return nullptr;
		}
	}
	c->cnx = evhttp_connection_base_new(base, c->dns, u.hote, u.port);
	c->minuterie = evtimer_new(base, minuterie_cb, c);
	c->delai = evtimer_new(base, delai_cb, c);
	c->horaire = event_new(base, -1, EV_PERSIST, horaire_cb, c);
	if (c->cnx == nullptr || c->minuterie == nullptr || c->delai == nullptr || c->horaire == nullptr) {
		erreur_fixer(err, 0, "mémoire épuisée");
		clickhouse_liberer(c);
		return nullptr;
	}
	// Délai par lecture et par écriture (libevent) ; le délai total de la requête est `delai`.
	evhttp_connection_set_timeout(c->cnx, (int)r->delai_s);
	evhttp_connection_set_retries(c->cnx, 0); // les nouveaux essais sont les nôtres, espacés
	evhttp_connection_set_max_body_size(c->cnx, CH_REPONSE_MAX);
	evhttp_connection_set_max_headers_size(c->cnx, CH_ENTETES_MAX);
	armer_evt(c->horaire, (int64_t)CH_MENAGE_S * 1000);
	armer(c, 0); // CREATE TABLE, depuis la boucle (puis durée de vie et premier contrôle de taille)
	return c;
}

void clickhouse_ajouter(struct clickhouse *c, const char *evt, size_t n)
{
	if (c == nullptr) {
		return;
	}
	(void)ch_file_ajouter(&c->file, evt, n);
	planifier(c);
}

void clickhouse_compteurs(const struct clickhouse *c, struct clickhouse_compteurs *k)
{
	*k = (struct clickhouse_compteurs){};
	if (c == nullptr) {
		return;
	}
	k->file = c->file.nb + c->lot_nb;
	k->inseres = c->inseres;
	k->jetes = c->file.jetes + c->jetes_lots;
	k->abandons = c->abandons;
	k->echecs = c->echecs;
	k->partitions_jetees = c->partitions_jetees;
	k->joignable = c->joignable;
}

[[nodiscard]] size_t clickhouse_descripteurs(const struct clickhouse *c)
{
	if (c == nullptr) {
		return 0;
	}
	if (c->dns == nullptr) {
		return 1;
	}
	int n = evdns_base_count_nameservers(c->dns);
	return 1 + (n > 1 ? (size_t)n : 1);
}

void clickhouse_liberer(struct clickhouse *c)
{
	if (c == nullptr) {
		return;
	}
	if (c->req != nullptr) {
		effacer_secret(c->req); // libérée juste après avec la connexion
	}
	if (c->cnx != nullptr) {
		evhttp_connection_free(c->cnx); // requête en cours libérée sans rappel
	}
	if (c->dns != nullptr) {
		evdns_base_free(c->dns, 0);
	}
	if (c->minuterie != nullptr) {
		event_free(c->minuterie);
	}
	if (c->delai != nullptr) {
		event_free(c->delai);
	}
	if (c->horaire != nullptr) {
		event_free(c->horaire);
	}
	ch_file_liberer(&c->file);
	free(c->lot);
	free(c->uri_insert);
	free(c->uri_lot);
	free(c->chemin);
	free(c->sql_parts);
	free(c->sql_ttl_lire);
	OPENSSL_cleanse(c->mot_de_passe, sizeof c->mot_de_passe);
	free(c);
}
