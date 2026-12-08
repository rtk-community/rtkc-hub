// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Sortie GELF 1.1 des événements (docs/extensions/historique-gelf.md § 2) : chaque événement du
// cœur (docs/contrats/evenements.md), déjà écrit en JSON, est repris dans un message GELF (JSON,
// jansson) envoyé en un datagramme UDP, sans compression ni découpage. Rien n'attend : socket
// non bloquante, un envoi par événement ; un envoi refusé (file pleine, erreur, message trop
// gros) jette le message et le compte. Une panne GELF n'arrête jamais le service NTRIP.

#ifndef CASTER_EVT_GELF_H
#define CASTER_EVT_GELF_H

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#include "commun/erreur.h"

enum {
	GELF_TAILLE_MAX = 8192,   // octets d'un datagramme (au-delà : message jeté et compté)
	GELF_ADRESSE_MAX = 64,    // texte de la clé events_gelf (« [IPv6]:port » compris)
};

// Lit « a.b.c.d:port » ou « [IPv6]:port » (adresse littérale, port 1 à 65 535 en décimal, sans
// nom d'hôte : aucune résolution, rien n'attend). Faux si le texte n'a pas cette forme.
[[nodiscard]] bool gelf_adresse_lire(const char *texte, struct sockaddr_storage *sa, socklen_t *lg);

// Message GELF 1.1 d'un événement `evenement` (`n` octets, JSON du contrat des événements) :
// « version », « host » (`hote`), « short_message » (« type reason_code »), « timestamp »
// (`unix_ms`, secondes avec millisecondes), « level » (syslog : 4 pour `alerte`, 5 pour
// `acces.refus` et `acces.ban`, 6 sinon), puis chaque champ de l'événement préfixé de « _ »
// (booléen : 0 ou 1 ; liste : textes joints par « , »). JSON compact, ASCII seul. Écrit dans
// `sortie` (`taille` octets, sans octet nul) ; faux si l'événement est illisible ou si le
// message dépasse `taille`.
[[nodiscard]] bool gelf_construire(const char *evenement, size_t n, const char *hote, int64_t unix_ms, char *sortie,
				   size_t taille, size_t *lg);

struct gelf {
	int fd;                          // -1 : fermée
	struct sockaddr_storage dest;
	socklen_t lg_dest;
	char texte[GELF_ADRESSE_MAX];    // adresse telle qu'écrite dans la configuration
	uint64_t envoyes;
	uint64_t jetes;
};

// Ouvre la socket UDP (non bloquante) vers `adresse` (forme de gelf_adresse_lire).
[[nodiscard]] bool gelf_ouvrir(struct gelf *g, const char *adresse, struct erreur *err);

// Construit et envoie le message d'un événement, sans attendre. Faux s'il est jeté (compté).
[[nodiscard]] bool gelf_envoyer(struct gelf *g, const char *evenement, size_t n, const char *hote, int64_t unix_ms);

void gelf_fermer(struct gelf *g);

#endif
