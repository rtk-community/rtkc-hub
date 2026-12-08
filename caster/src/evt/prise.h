// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Prise des événements (docs/contrats/evenements.md § 2) : client SOCK_SEQPACKET non bloquant
// vers caster-nats. Rien n'attend jamais : prise absente, pas encore connectée, pleine ou en
// erreur, l'événement est jeté et compté. Dossier à l'utilisateur effectif, sans droit pour le
// groupe ni les autres ; programme d'en face vérifié (SO_PEERCRED). Linux seulement :
// SO_PEERCRED n'est pas dans POSIX (voir prise.c).

#ifndef CASTER_EVT_PRISE_H
#define CASTER_EVT_PRISE_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

enum { EVT_PRISE_CHEMIN_MAX = 107 }; // sun_path (108) moins l'octet nul

// Raisons d'un événement jeté (docs/contrats/metrics.md § 4.6), dans l'ordre de la page.
enum evt_jet {
	EVT_JET_NON_CONNECTEE, // prise absente ou pas encore connectée
	EVT_JET_PLEINE,        // EAGAIN, ENOBUFS : la prise reste
	EVT_JET_ERREUR,        // fermée en face, autre erreur, écriture partielle : la prise est fermée
	EVT_JET_INVALIDE,      // événement mal formé ou trop gros, jamais écrit
	EVT_JET_MEMOIRE,       // mémoire manquante avant l'écriture
	EVT_JET_RETARD,        // totaux d'une période pas encore écrits quand la suivante commence
	EVT_JETS,
};

struct evt_prise {
	int fd;                           // -1 : pas connectée
	char chemin[EVT_PRISE_CHEMIN_MAX + 1];
	bool perte_dite;                  // ligne « unavailable » déjà écrite depuis la dernière connexion
	time_t dernier_avis_dossier;      // une ligne par minute au plus (horloge monotone, s)
	time_t dernier_avis_pair;
	uint64_t jetes;                   // jetés depuis la dernière connexion réussie
	uint64_t jetes_total;
	uint64_t jetes_raison[EVT_JETS]; // jetes_total réparti par raison
	uint64_t envoyes_total;
};

// Faux si le chemin est vide ou trop long pour une prise Unix.
[[nodiscard]] bool evt_prise_init(struct evt_prise *p, const char *chemin);

// Essaie de se connecter si la prise ne l'est pas (au plus une fois par appel ; l'appelant
// appelle chaque seconde). `maintenant` : secondes d'une horloge monotone (lignes du journal
// espacées). Vrai si la prise vient d'être connectée : l'appelant écrit alors en premier
// l'événement prise_connectee, avec `jetes`, puis appelle evt_prise_remettre_jetes.
[[nodiscard]] bool evt_prise_essayer(struct evt_prise *p, time_t maintenant);

[[nodiscard]] bool evt_prise_connectee(const struct evt_prise *p);

// Envoie un message entier, sans attendre. Faux si le message est jeté (compté).
[[nodiscard]] bool evt_prise_envoyer(struct evt_prise *p, const char *message, size_t n);

// Compte un événement jeté avant d'arriver à la prise (trop gros, mal formé, mémoire), avec sa
// raison ; une raison hors liste compte comme EVT_JET_INVALIDE.
void evt_prise_jeter(struct evt_prise *p, enum evt_jet raison);

// Octets que le noyau garde encore pour caster-nats sur la prise (file d'envoi, comptés par le
// noyau, en-têtes de ses tampons compris : ioctl SIOCOUTQ, Linux) ; 0 si la prise n'est pas
// connectée ou si le noyau ne répond pas.
[[nodiscard]] uint64_t evt_prise_en_attente(const struct evt_prise *p);

void evt_prise_remettre_jetes(struct evt_prise *p);

void evt_prise_fermer(struct evt_prise *p);

#endif
