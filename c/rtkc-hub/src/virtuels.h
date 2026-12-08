/*
 * Points de montage virtuels du caster (NEAR, NEAR4, VBS) : relevé de GET /adm/api/v1/virtual
 * (contrat du caster C, docs/contrats/admin-api.md § 6), PROPRE AU HUB C (décision du
 * 02/12/2026 : aucune fonction nouvelle en Rust ; le hub Rust n'a ni ce relevé ni la route).
 *
 * mh-poller relève l'adresse à chaque collecte des sessions (5 s) et garde le dernier relevé
 * dans la table `settings` (clé MH_VIRT_KEY) : les deux programmes du hub C ne se parlent que
 * par la base, et une table nouvelle demanderait une migration que le hub Rust refuserait.
 * mh-backoffice le sert tel quel par GET /api/v1/caster/virtual (routes_caster.c).
 *
 * Relevé gardé (objet JSON) :
 *   state       "ok" (réponse lue), "absent" (404 : fonction éteinte ou caster ancien),
 *               "error" (pas de réponse, statut autre, réponse illisible)
 *   at          heure du dernier relevé « ok » ou « absent » (UTC, AAAA-MM-JJTHH:MM:SS.mmmZ)
 *   error, error_at   raison et heure de la dernière erreur (null si le dernier relevé a réussi)
 *   mountpoints, mountpoints_total, rovers, rovers_total, bases, bases_total, truncated :
 *               ceux du caster (état « ok »), noms décodés ; gardés tels quels en cas d'erreur
 *               (le dernier relevé réussi reste affiché, avec la date).
 * Ni position, ni GGA, ni adresse IP : le caster n'en donne pas et rien n'est ajouté.
 */
#ifndef MH_VIRTUELS_H
#define MH_VIRTUELS_H

#include <jansson.h>
#include <stddef.h>

#include "compat.h"
#include "buf.h"
#include "config.h"
#include "db.h"

#define MH_VIRT_KEY "caster:virtual"
/* Bornes du contrat (§ 6.2) : au-delà, la liste est coupée et `truncated` vaut true. */
#define MH_VIRT_MAX_MP 1000
#define MH_VIRT_MAX_ROVERS 10000
#define MH_VIRT_MAX_BASES 10000
/* Nom décodé (point de montage, base, compte) : au plus 255 octets, sinon réponse refusée. */
#define MH_VIRT_MAX_NAME 255
/* Types RTCM d'un filtre (pass, types d'une conversion) et conversions : au plus 256. */
#define MH_VIRT_MAX_LIST 256

typedef enum { MH_VIRT_OK, MH_VIRT_ABSENT, MH_VIRT_ERROR } mh_virt_state;

/* Texte du caster en clair : chaque caractère (lu par jansson depuis \u00XX) est un OCTET
 * (U+0000 à U+00FF), la suite d'octets est relue en UTF-8. Octet de contrôle (0x00-0x1F, 0x7F,
 * U+0080-U+009F) ou suite UTF-8 invalide : U+FFFD. 0 et le texte (UTF-8 valide) dans out, ou -1
 * si un caractère dépasse U+00FF (hors contrat) ou si le nom dépasse MH_VIRT_MAX_NAME octets. */
NODISCARD int mh_virt_name(const char *s, size_t n, mh_buf *out);

/* Lit le corps de /virtual : 0 et l'objet normalisé (mountpoints… truncated, noms décodés,
 * listes bornées) dans *out, à libérer ; -1 et la raison (française, sans donnée reçue) dans err.
 * Clés inconnues ignorées ; clé du contrat absente ou de mauvais type : refusé. */
NODISCARD int mh_virt_parse(const char *s, size_t n, json_t **out, char *err, size_t el);

/* Relevé à garder d'après l'échange : `answered` faux = pas de réponse ; sinon statut et corps.
 * `at` : heure du relevé. *doc reçoit l'objet à écrire (à libérer) ; nullptr si mémoire. */
mh_virt_state mh_virt_snapshot(bool answered, int status, const char *body, size_t n, const char *at,
			       json_t **doc);

/* Un tour de collecte : GET /adm/api/v1/virtual (Authorization: Basic), relevé écrit sous
 * MH_VIRT_KEY (« error » : fusionné, le dernier relevé réussi est gardé). *last : état du tour
 * précédent (-1 au départ), pour ne journaliser qu'aux changements. La connexion à la base n'est
 * prise qu'après la réponse du caster. */
void mh_virt_collect(const mh_config *cfg, mh_db_pool *pool, int *last);

#endif
