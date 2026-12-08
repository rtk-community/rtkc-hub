/* API des rovers : ce que les routes partagent (routes_rover_public.c : rover::public_bases). */
#ifndef MH_ROVER_H
#define MH_ROVER_H

#include "comptes.h"

/* rover::PublicBase */
typedef struct {
	char *mp;
	double lat, lon;
	const char *kind, *health, *signal_quality, *reference_frame, *reference_point;
	char *state, *verdict;
	bool fresh, near_eligible, has_age;
	double age_s;
	int64_t reference_generation;
	json_t *json; /* PublicBase::json */
} pub_base;

/* rover::public_bases : 0 et les bases (mh_pub_free), ou -1 et l'erreur écrite (503). */
/* Idem sans requête : -1 et `*err` (résultat en erreur à prendre, nullptr pour la mémoire). */
NODISCARD int mh_public_bases_db(mh_db *db, pub_base **out, size_t *nout, PGresult **err);
NODISCARD int mh_public_bases(mh_ctx *c, mh_db *db, pub_base **out, size_t *nout);
void mh_pub_free(pub_base *b, size_t n);

/* rover_events::emit (routes_rover_events.c) : `data` texte JSON ; 0, ou -1. */
NODISCARD int mh_rover_emit(mh_db *db, const char *device, const char *kind, const char *sev, const int64_t *session,
			    const char *mp, const char *data, const char *message);
/* rover_events::load_events : tableau, ou nullptr et `*err` (résultat en erreur, à prendre). */
NODISCARD json_t *mh_rover_load_events(mh_db *db, const char *device, int64_t after, PGresult **err);

#endif
