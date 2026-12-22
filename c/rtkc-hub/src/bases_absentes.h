/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bases « proxy » et table des sources du caster local, PROPRE AU HUB C (migration 0185 ;
 * docs/hub-c/bases-absentes.md).
 *
 * Une base qui POUSSE son flux vers notre caster est une base « locale » : sa ligne est dans la
 * table « LOCAL » de /sourcetables et elle est inscrite par l'équipe (origine « local »). Une entrée
 * d'une autre table de /sourcetables est seulement RELAYÉE depuis un caster amont : ce n'est pas une
 * base du réseau. Réglage « bases:table_sources » de `settings`, document JSON :
 *
 *   relayees        vrai : mh-poller enregistre (et tient à jour) chaque entrée relayée comme base
 *                   d'origine « proxy », comme le faisait le hub Rust. Absent ou faux (DÉFAUT) :
 *                   aucune entrée relayée n'est enregistrée ni réécrite.
 *   absence_jours   durée, en jours entiers de 1 à 365, au-delà de laquelle une base proxy plus vue
 *                   dans la table des sources (ni comme source vivante) devient « absente ». Absent
 *                   ou hors bornes : 7 jours (DÉFAUT). Sept jours couvrent une coupure d'un long
 *                   week-end ou une maintenance du caster amont sans faire basculer les bases d'un
 *                   réseau relayé de bonne foi, et restent assez courts pour qu'un relais coupé ne
 *                   laisse pas des bases mortes dans les comptes pendant des semaines.
 *   fermer_alertes  vrai (DÉFAUT) : les alertes ouvertes d'une base archivée ou absente sont closes
 *                   (MH_BA_SQL_FERMER_ALERTES). Faux : elles restent ouvertes, comme dans le hub
 *                   Rust (le banc le règle ainsi pour comparer ce que les deux hubs ont en commun).
 *
 * Une base absente sort des comptes « bases du réseau » (GET /api/v1/bases-live, Accueil), de la
 * disponibilité, des alertes (ses alertes ouvertes sont closes à son passage ; la surveillance et la
 * règle « muette » ne la suivent plus) et de la carte ; elle reste dans `bases` (rien n'est supprimé
 * automatiquement), visible dans GET /api/v1/bases-absentes. Elle revient d'elle-même si elle
 * réapparaît dans la table des sources.
 *
 * Lecture pure (essayée par tests/test_bases_absentes.c, fuzzée par fuzz/fuzz_bases_absentes.c).
 */
#ifndef MH_BASES_ABSENTES_H
#define MH_BASES_ABSENTES_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "compat.h"

#define MH_BA_CLE "bases:table_sources"
enum { MH_BA_JOURS_DEFAUT = 7, MH_BA_JOURS_MIN = 1, MH_BA_JOURS_MAX = 365, MH_BA_MAX = 4096 };

typedef struct {
	bool relayees;
	int jours;
	bool fermer_alertes;
} mh_ba_reglage;

/* Valeurs par défaut : entrées relayées non enregistrées, 7 jours, alertes closes. */
mh_ba_reglage mh_ba_defaut(void);

/* Lit le texte JSON du réglage (n octets). Vrai si c'est un objet lisible : chaque champ absent, d'un
 * autre type ou hors bornes vaut sa valeur par défaut. Faux sinon (texte illisible, trop long, octet
 * nul) : *out vaut les valeurs par défaut. */
NODISCARD bool mh_ba_lire(const char *s, size_t n, mh_ba_reglage *out);

/* Vrai si j est une durée permise (MH_BA_JOURS_MIN à MH_BA_JOURS_MAX). */
NODISCARD bool mh_ba_jours_ok(int64_t j);

/* Décalage de l'horloge d'essai (variable MH_ESSAI_DECALAGE_HORLOGE_S, secondes entières, signe
 * permis, au plus 10 ans) : 0 sans variable ou si le texte n'est pas un entier dans les bornes. Ne
 * sert qu'aux essais : il avance l'instant que mh-poller compare à la durée d'absence. En ligne (lu
 * par mh-poller, dont les sources servent aussi à d'autres programmes). */
static inline int64_t mh_ba_decalage(const char *s)
{
	if (!s || !*s)
		return 0;
	char *fin = nullptr;
	errno = 0;
	long long v = strtoll(s, &fin, 10);
	if (errno || !fin || *fin || fin == s || v > 315576000LL || v < -315576000LL)
		return 0;
	return (int64_t)v;
}

/* Condition SQL « la base `a`.mountpoint est absente de la table des sources » (littéral, à
 * concaténer dans une requête ; `a` est l'alias de la table qui porte la colonne mountpoint). */
#define MH_BA_SQL_ABSENTE(a)                                                                       \
	"EXISTS (SELECT 1 FROM base_sourcetable_presence ba_ WHERE ba_.mountpoint = " a ".mountpoint" \
	" AND ba_.absent_since IS NOT NULL)"

/* Réglage lu en SQL (mh-poller, sans jansson côté requête) : colonnes relayees (bool), jours (int). */
#define MH_BA_SQL_REGLAGE                                                                          \
	"SELECT COALESCE((SELECT CASE WHEN jsonb_typeof(value->'relayees') = 'boolean'"                   \
	"                             THEN (value->'relayees')::boolean END"                              \
	"                   FROM settings WHERE key = '" MH_BA_CLE "' AND jsonb_typeof(value) = 'object'), false)," \
	"       COALESCE((SELECT j FROM (SELECT CASE WHEN jsonb_typeof(value->'absence_jours') = 'number'"    \
	"                                             AND (value->>'absence_jours') ~ '^[0-9]{1,3}$'"       \
	"                                            THEN (value->>'absence_jours')::int END AS j"          \
	"                                  FROM settings WHERE key = '" MH_BA_CLE "'"                       \
	"                                   AND jsonb_typeof(value) = 'object') x"                          \
	"                  WHERE j BETWEEN 1 AND 365), 7)"

/* Fermeture des alertes ouvertes des bases qui ne sont plus suivies : base archivée (par Vigie,
 * l'API ou du SQL direct) ou base proxy absente de la table des sources. Fermeture datée
 * (resolved_at) avec sa raison dans data.fermeture.raison (« base archivée » ou « base absente de la
 * table des sources ») quand data est un objet ou vide. $1 : une seule base, ou NULL pour toutes.
 * Une base remise en service est de nouveau suivie : ses alertes se rouvrent selon les règles
 * habituelles. Rien n'est clos si le réglage dit « fermer_alertes » faux. Rend la clé et la base de
 * chaque alerte close. */
#define MH_BA_SQL_FERMER_ALERTES                                                                   \
	"UPDATE alerts a SET resolved_at = now(),"                                                 \
	"       data = CASE WHEN a.data IS NULL OR jsonb_typeof(a.data) = 'object'"               \
	"                   THEN COALESCE(a.data, '{}'::jsonb) || jsonb_build_object('fermeture',"  \
	"                        jsonb_build_object('raison', CASE WHEN b.state = 'archived' THEN 'base archivée'" \
	"                                                          ELSE 'base absente de la table des sources' END))" \
	"                   ELSE a.data END"                                                       \
	"  FROM bases b"                                                                            \
	" WHERE a.resolved_at IS NULL AND a.mountpoint = b.mountpoint"                             \
	"   AND ($1::text IS NULL OR b.mountpoint = $1::text)"                                     \
	"   AND (b.state = 'archived' OR " MH_BA_SQL_ABSENTE("b") ")"                              \
	"   AND COALESCE((SELECT CASE WHEN jsonb_typeof(s.value->'fermer_alertes') = 'boolean'"     \
	"                             THEN (s.value->'fermer_alertes')::boolean END"                \
	"                   FROM settings s WHERE s.key = '" MH_BA_CLE "'"                          \
	"                    AND jsonb_typeof(s.value) = 'object'), true)"                          \
	" RETURNING a.key, a.mountpoint"

#endif
