/*
 * Notifications des alertes (crates/hub/src/alerts.rs : dispatch, notify_owners) : webhook et
 * Telegram (POST JSON, reqwest avec un délai de 10 s), courriel au propriétaire (mail.c), mémoire
 * des envois en cours (Deliveries : un canal servi n'est pas rejoué, propriétaire en échec mis de
 * côté 10 s, 20 s… jusqu'à 10 min). Appelé par mh-poller toutes les 10 s.
 */
#ifndef MH_NOTIFY_H
#define MH_NOTIFY_H

#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "config.h"
#include "db.h"

/* POST JSON (http:// ou https://, certificat et nom vérifiés par les autorités du système, délai
 * 10 s) : 0 et le statut HTTP si une réponse est arrivée, -1 sinon. Les redirections ne sont pas
 * suivies. */
NODISCARD int mh_http_post_json(const char *url, const char *body, size_t n, int *status);
/* Idem pour une adresse saisie par un utilisateur : le nom est résolu, et l'envoi est refusé (-1)
 * si une de ses adresses est locale, privée ou non routable. La connexion vise l'adresse contrôlée. */
NODISCARD int mh_http_post_json_public(const char *url, const char *body, size_t n, int *status);
/* Vrai si l'adresse (4 ou 16 octets) est routable sur Internet : ni boucle locale, ni réseau privé,
 * ni lien local, ni 0.0.0.0/8, ni 100.64.0.0/10, ni multidiffusion, ni IPv6 qui cache une telle IPv4. */
NODISCARD bool mh_ip_publique(const unsigned char *a, size_t len);
/* Idem avec `nh` en-têtes de plus (paires nom, valeur dans `hdrs`), délai d'inactivité
 * `timeout_s`, corps de réponse de `max_body` octets au plus, gardé dans `resp` (si non nul). */
NODISCARD int mh_http_post(const char *url, const char *const *hdrs, size_t nh, const char *body, size_t n,
			   int timeout_s, size_t max_body, int *status, mh_buf *resp);

/* alerts::dispatch : 0, ou -1 (message dans err). */
NODISCARD int mh_alerts_dispatch(mh_db *db, const mh_config *cfg, char *err, size_t el);

/* Deliveries (pure ; essais) */
NODISCARD bool mh_deliv_pending(bool owner, int64_t id, bool resolved, unsigned channel);
void mh_deliv_sent(bool owner, int64_t id, bool resolved, unsigned channel);
void mh_deliv_forget(bool owner, int64_t id, bool resolved);
void mh_deliv_failed(int64_t owner, int64_t now_ms);
void mh_deliv_delivered(int64_t owner);
/* Propriétaires mis de côté à l'instant `now_ms` : nombre écrit dans out (au plus max). */
size_t mh_deliv_waiting(int64_t now_ms, int64_t *out, size_t max);
void mh_deliv_reset(void);

#define MH_CH_WEBHOOK 1u
#define MH_CH_TELEGRAM 2u
#define MH_CH_MAIL 4u

#endif
