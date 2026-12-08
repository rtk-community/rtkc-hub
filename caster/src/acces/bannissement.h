// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Bannissement progressif (extension de ce caster, absente de l'actuel : docs/extensions/acces.md,
// objectif 3 de docs/conception.md). Une adresse qui fait `echecs` authentifications fausses en
// `fenetre` secondes est bannie `premiere` secondes ; chaque nouveau bannissement double la
// durée, jusqu'à `maximum` ; elle revient à `premiere` après BAN_OUBLI_S sans échec. L'adresse est
// celle du client après la ligne PROXY ou X-Forwarded-For d'un mandataire de confiance (comme
// les quotas) ; une adresse IPv6 compte pour son préfixe /64 (une machine en a des milliards).
// Fonctions pures : l'heure (millisecondes d'une horloge monotone) est donnée par l'appelant ;
// réglages en secondes. Un bannissement dure au moins sa durée, à la milliseconde près (une
// horloge en secondes entières l'aurait raccourci jusqu'à une seconde).

#ifndef CASTER_ACCES_BANNISSEMENT_H
#define CASTER_ACCES_BANNISSEMENT_H

#include <stddef.h>
#include <stdint.h>

#include "net/adresse.h"

enum {
	BAN_OUBLI_S = 86400,        // durée sans échec après laquelle une adresse est oubliée
	BAN_ENTREES_MAX = 65536,    // adresses suivies au plus (au-delà : la moins active est oubliée)
	BAN_EVICTION_ESSAIS = 64,   // adresses vues au plus pour en oublier une (table pleine)
};

struct ban_reglage {
	uint32_t echecs;  // 0 : bannissement désactivé
	int64_t fenetre;  // secondes
	int64_t premiere; // secondes
	int64_t maximum;  // secondes
};

struct ban_entree;

struct bannissement {
	struct ban_entree **cases;
	size_t nb_cases;
	size_t nb;          // adresses suivies
	size_t max;         // au plus
	struct ban_reglage reglage;
	bool plein;         // un échec n'a pas pu être suivi (table pleine) depuis le dernier appel à ban_plein
	bool evince_actif;  // une adresse avec des échecs dans sa fenêtre a été oubliée (ban_evince_actif)
	struct ban_entree *tete;  // liste par activité : la plus ancienne en tête
	struct ban_entree *queue;
	int64_t derniere_purge_pleine; // une purge complète au plus par seconde quand la table est pleine
	unsigned long nb_purges_pleines; // purges complètes faites pour une table pleine (essais)
};

// Clé de bannissement d'une adresse : IPv4 telle quelle, IPv6 réduite à son /64, IPv4 vue en
// IPv6 (::ffff:a.b.c.d) ramenée à IPv4 ; port 0.
void ban_cle(const struct adresse *a, struct adresse *cle);

[[nodiscard]] bool ban_init(struct bannissement *b, size_t nb_cases, size_t max_entrees, const struct ban_reglage *r);

void ban_liberer(struct bannissement *b);

// Nouveaux réglages (rechargement). Bannissement désactivé : tout est oublié ; sinon les
// bannissements en cours gardent leur fin.
void ban_regler(struct bannissement *b, const struct ban_reglage *r);

// Adresse bannie à l'instant `maintenant_ms` ? `*fin_ms` (facultatif) reçoit alors la fin.
[[nodiscard]] bool ban_actif(const struct bannissement *b, const struct adresse *a, int64_t maintenant_ms, int64_t *fin_ms);

// Une authentification fausse de `a`. Rend la durée du bannissement qui commence (0 : aucun).
[[nodiscard]] int64_t ban_echec(struct bannissement *b, const struct adresse *a, int64_t maintenant_ms);

// Retire les adresses qui n'ont plus rien à retenir (ni bannissement en cours, ni échec dans la
// fenêtre, ni durée doublée à garder). À appeler de temps en temps.
void ban_purger(struct bannissement *b, int64_t maintenant);

// Table pleine pour une adresse nouvelle : les adresses périmées sont retirées (une purge au
// plus par seconde) ; sinon l'adresse **la moins récemment active** est oubliée (dernier échec,
// ou fin de bannissement, qui compte comme une activité) : une adresse bannie n'est jamais
// oubliée, elle repasse en fin de liste. Coût borné : au plus BAN_EVICTION_ESSAIS adresses vues.
// Si elles sont toutes bannies, l'échec n'est pas suivi (signalé par ban_plein).
// Vrai si un échec n'a pas pu être suivi depuis le dernier appel (puis remis à faux).
[[nodiscard]] bool ban_plein(struct bannissement *b);

// Cohérence interne (essais unitaires) : liste par activité chaînée dans les deux sens, de même
// longueur que la table, chaque entrée retrouvée dans sa case, au plus `max` entrées.
[[nodiscard]] bool ban_coherente(const struct bannissement *b);

// Vrai si, depuis le dernier appel, une adresse qui avait des échecs dans sa fenêtre en cours a
// été oubliée pour faire place (puis remis à faux) : à signaler, la table est sous pression.
[[nodiscard]] bool ban_evince_actif(struct bannissement *b);

#endif
