/*
 * Mises à jour des stations et firmwares des récepteurs (crates/hub/src/updates.rs) : clé de
 * publication Ed25519 (format PKCS#8 v2 de ring), JSON canonique et signature, versions, découpage
 * d'un plan en lots, changement de clé. Les routes sont dans routes_updates.c et
 * routes_receivers.c.
 */
#ifndef MH_UPDATES_H
#define MH_UPDATES_H

#include <jansson.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

/* api::updates::ROTATION : un seul changement de clé à la fois, et pas pendant une signature. */
extern pthread_mutex_t mh_upd_rotation;

/* updates::signing_key (station.c) : graine (si `seed`) et clé publique ; créée si absente. */
NODISCARD int mh_upd_signing_key(const char *dir, unsigned char *seed, unsigned char pub[32]);
/* updates::public_key_string : « ed25519:<base64> ». */
void mh_upd_key_string(const unsigned char pub[32], char out[64]);
/* Clé publique gardée en mémoire (PUBLIC_KEY) remplacée (rotate_key). */
void mh_upd_cache_set(const char *key);

/* updates::sign : « ed25519:<base64 de la signature de canonical(v)> » dans out (≥ 100). */
NODISCARD int mh_upd_sign(const unsigned char seed[32], const json_t *v, char out[100]);
const char *mh_publication_key(void);
/* updates::version_ok */
NODISCARD bool mh_upd_version_ok(const char *v, size_t n);
/* updates::generate_pkcs8 : nouvelle graine et sa clé publique. */
NODISCARD int mh_upd_generate(unsigned char seed[32], unsigned char pub[32]);
/* updates::stage_rotation : `dir/signing.key.new-<stamp>` (0600, synchronisé) ; chemin dans out. */
NODISCARD int mh_upd_stage(const char *dir, const unsigned char seed[32], const unsigned char pub[32],
			   const char *stamp, char out[1024]);
/* updates::commit_rotation : 0, ou -1 et le message de l'erreur dans err. */
NODISCARD int mh_upd_commit(const char *dir, const char *staged, const char *stamp, char err[256]);

/* ---- plan par lots (updates::Plan, Batch, assign) ---- */
typedef struct {
	int64_t at_s;
	int32_t at_ns;
	bool has_share, has_min, has_mps;
	double share;
	uint64_t min;
	char **mps; /* alloués */
	size_t *mpl;
	size_t nmps;
} mh_batch;

typedef struct {
	mh_batch *b; /* alloué */
	size_t nb;
	int64_t window_min, jitter_min;
} mh_plan;

typedef struct {
	char *mp; /* pointe dans la liste donnée à mh_upd_assign */
	size_t mpl;
	size_t batch;
	int64_t nb_s, na_s;
	int32_t nb_ns, na_ns;
} mh_slot;

void mh_plan_free(mh_plan *p);
/* Plan lu comme serde (#[serde(flatten)] dans NewRollout : depuis les paires [clé, valeur] non
 * reconnues, valeurs relues comme serde_json::Value) : 0, ou -1 et le message de serde. */
NODISCARD int mh_plan_from_pairs(const json_t *pairs, mh_plan *p, mh_buf *err);
/* serde_json::to_value(&plan) ; nouvelle valeur ou nullptr. */
NODISCARD json_t *mh_plan_json(const mh_plan *p);
/* updates::assign : 0 et les créneaux (tableau alloué, `*out`), ou -1 et le message ; -2 si le
 * Rust paniquerait (date hors de la plage de chrono). */
NODISCARD int mh_upd_assign(const mh_plan *p, char **mps, size_t *mpl, size_t n, uint64_t salt, mh_slot **out,
			    size_t *nout, mh_buf *err);

#endif
