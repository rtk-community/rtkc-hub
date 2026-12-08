// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Client ClickHouse du caster (docs/extensions/clickhouse.md) : interface HTTP de ClickHouse par
// le client HTTP de libevent, dans la boucle du service, sans jamais attendre. Les événements
// attendent dans une file bornée (stats/lot.h) ; un lot part quand il atteint sa taille, ou au
// plus tard `intervalle_ms` après le premier événement en attente ; un lot en échec est réessayé
// avec une attente qui double (0,5 s à 30 s), `essais_max` fois au plus, sous le même jeton de
// déduplication. Au démarrage, la durée de vie de la table est relue et corrigée si elle n'est
// pas celle du réglage. Une fois par heure (et au démarrage), la taille de la table est relue et
// les plus vieux jours sont supprimés au-delà du plafond. ClickHouse lent, arrêté ou injoignable :
// la file se remplit, puis les plus anciens événements sont jetés et comptés ; le service NTRIP
// ne voit rien.

#ifndef CASTER_STATS_CLICKHOUSE_H
#define CASTER_STATS_CLICKHOUSE_H

#include <stddef.h>
#include <stdint.h>

#include "commun/erreur.h"

struct event_base;
struct clickhouse;

enum {
	CH_ATTENTE_MIN_MS = 500,    // premier nouvel essai après un échec
	CH_ATTENTE_MAX_MS = 30000,  // plafond de l'attente, doublée à chaque échec
	CH_REPONSE_MAX = 64 << 10,  // corps de réponse lu au plus (au-delà : échec)
	CH_ENTETES_MAX = 16 << 10,  // en-têtes de réponse lus au plus
	CH_MENAGE_S = 3600,         // contrôle de taille : au démarrage, puis toutes les heures
};

struct clickhouse_reglage {
	const char *url;         // « http://hôte:port[/chemin] » (ch_url_lire)
	const char *base;        // ch_nom_valide
	const char *table;
	const char *utilisateur; // nul : aucun en-tête d'utilisateur (compte « default » du serveur)
	const char *mot_de_passe; // nul : aucun ; copié (l'appelant efface le sien)
	size_t file_max;
	size_t lot_max;
	int64_t intervalle_ms;
	int64_t delai_s;         // délai total d'une requête (connexion, envoi, réponse)
	int64_t ttl_jours;       // durée de vie des lignes (jours), 0 à CH_TTL_MAX_JOURS ; 0 : aucune
	uint32_t essais_max;     // essais d'un même lot avant de le jeter (≥ 1)
	int64_t plafond_mo;      // taille de la table (Mio) au-delà de laquelle les plus vieux jours
				 // sont jetés, 0 à CH_PLAFOND_MAX_MO ; 0 : pas de plafond
};

struct clickhouse_compteurs {
	uint64_t file;      // événements en attente (lot en cours d'envoi compris)
	uint64_t inseres;   // événements acceptés par ClickHouse
	uint64_t jetes;     // événements jetés (file pleine, lot refusé, essais épuisés)
	uint64_t abandons;  // dont : lots jetés après `essais_max` essais (événements)
	uint64_t echecs;    // requêtes en échec (connexion, délai, réponse autre que 2xx)
	uint64_t partitions_jetees; // partitions supprimées par le contrôle de taille
	bool joignable;     // dernière requête réussie
};

// Crée le client et lance le CREATE TABLE. Nul en cas d'échec (`err` dit pourquoi, sans
// recopier de secret).
[[nodiscard]] struct clickhouse *clickhouse_creer(struct event_base *base, const struct clickhouse_reglage *r,
						  struct erreur *err);

// Rechargement : nouvelle durée de vie (la table est relue puis corrigée par ALTER TABLE … MODIFY
// TTL ou REMOVE TTL) et nouveau plafond de taille (contrôle aussitôt). Faux, sans rien changer,
// si une valeur est hors des bornes ou si `c` est nul.
[[nodiscard]] bool clickhouse_regler(struct clickhouse *c, int64_t ttl_jours, int64_t plafond_mo);

// Met un événement (objet JSON compact, `n` octets) en file. Ne fait jamais attendre.
void clickhouse_ajouter(struct clickhouse *c, const char *evt, size_t n);

void clickhouse_compteurs(const struct clickhouse *c, struct clickhouse_compteurs *k);

// Descripteurs que le client peut ouvrir : la connexion HTTP, plus une prise UDP par serveur de
// noms quand l'hôte est un nom (evdns). 0 pour nullptr.
[[nodiscard]] size_t clickhouse_descripteurs(const struct clickhouse *c);

// Libère tout ; ce qui attend encore est perdu (rien n'est envoyé à l'arrêt). Efface le mot de
// passe. Accepte nullptr.
void clickhouse_liberer(struct clickhouse *c);

#endif
