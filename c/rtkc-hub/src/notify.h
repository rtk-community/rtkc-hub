/*
 * Notifications des alertes (crates/hub/src/alerts.rs : dispatch, notify_owners) : webhook et
 * Telegram (POST JSON, reqwest avec un délai de 10 s), courriel au propriétaire (mail.c). Appelé par
 * mh-poller, un tour commençant au plus toutes les 10 s.
 *
 * ÉCART VOULU avec le Rust (docs/hub-c/architecture.md, section 7) : chaque canal avance seul. Un
 * canal en panne ne retient ni l'autre canal, ni les alertes suivantes de l'autre canal.
 *   - Une alerte servie sur un canal et pas encore sur l'autre est inscrite en base (settings, clé
 *     « alertes:canaux_servis ») : elle n'y repart pas, même après un redémarrage de mh-poller.
 *   - Un canal qui échoue s'arrête pour ce tour et passe après les autres au suivant ; un canal lent
 *     cède la place au bout de 10 s.
 *   - Un canal qui revient reçoit d'abord les alertes récentes, puis l'arriéré (plus de 2 min) à
 *     raison de 3 messages par tour en plus, les alertes encore ouvertes et critiques en tête.
 *   - Une alerte refusée par un canal qui répond passe après les autres pendant 10 min.
 *   - Bases muettes en même temps (caster arrêté, redémarré, accès réseau coupé) : un message qui
 *     résume et une seule fin, au lieu d'un message par base (regrouper).
 *   - Propriétaires : de même, par propriétaire et par canal ; un canal en échec attend 10 s, 20 s…
 *     jusqu'à 10 min.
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

/* Requête complète, pour les services dont l'adresse se règle dans le back-office (assistant IA). Le nom
 * est résolu, `filtre` juge TOUTES ses adresses, et la connexion vise l'adresse contrôlée. Aucune
 * redirection n'est suivie. */
typedef struct {
	const char *url;
	bool get; /* GET sans corps, sinon POST JSON */
	bool (*filtre)(const unsigned char *ip, size_t len, void *arg); /* 4 ou 16 octets ; nul : aucun contrôle */
	void *arg;
	const char *const *hdrs; /* paires nom, valeur */
	size_t nh;
	const char *body;
	size_t n;
	int timeout_s;
	size_t max_body;
} mh_http_demande;
typedef enum {
	MH_HTTP_REPONSE = 0,	  /* une réponse est arrivée : `status` */
	MH_HTTP_PANNE = -1,	  /* adresse illisible, connexion ou TLS : rien de la demande n'est parti */
	MH_HTTP_NOM_INCONNU = -2, /* le nom ne se résout pas */
	MH_HTTP_IP_REFUSEE = -3,  /* `filtre` a refusé une des adresses : aucune connexion */
	MH_HTTP_SANS_REPONSE = -4 /* partie, au moins en partie, mais aucune réponse entière : délai, coupure,
				   * réponse trop grosse ou illisible. L'autre bout a pu la traiter. */
} mh_http_issue;
NODISCARD mh_http_issue mh_http_demander(const mh_http_demande *d, int *status, mh_buf *resp);

/* Adresses des administrateurs qui reçoivent les alertes générales du réseau. */
#define MH_DEST_ADMIN "role='admin' AND NOT disabled AND kind='human' AND email LIKE '%@%'"

/* Un message aux administrateurs sans passer par la base (alertes_directes.h) : webhook, Telegram et courriel ;
 * `note` finit le texte. Vrai si un canal au moins l'a pris. */
bool mh_notifier_administrateurs(const mh_config *cfg, const char *level, const char *source, const char *mp, const char *message,
				 bool resolved, const char *note, char *const *courriels, size_t n);

/* alerts::dispatch : 0, ou -1 (message dans err). */
NODISCARD int mh_alerts_dispatch(mh_db *db, const mh_config *cfg, char *err, size_t el);

/* Deliveries (pure ; essais) : envois partis mais pas encore inscrits en base (base coupée entre
 * l'envoi et l'inscription ; owner : compte du propriétaire, 0 pour le réseau), mise de côté par
 * propriétaire et par canal, alertes refusées. */
NODISCARD bool mh_deliv_pending(int64_t owner, int64_t id, bool resolved, unsigned channel);
void mh_deliv_sent(int64_t owner, int64_t id, bool resolved, unsigned channel);
void mh_deliv_forget(int64_t owner, int64_t id, bool resolved, unsigned channel);
void mh_deliv_failed(int64_t owner, unsigned channel, int64_t now_ms);
void mh_deliv_delivered(int64_t owner, unsigned channel);
/* Propriétaires mis de côté sur ce canal à l'instant `now_ms` : nombre écrit dans out (au plus max). */
size_t mh_deliv_waiting(int64_t now_ms, unsigned channel, int64_t *out, size_t max);
#define MH_DELIV_REFUS_MAX 256
#define MH_DELIV_REFUS_MS 600000
/* Alerte refusée par un canal qui répond ; oubliée à l'envoi réussi ou après 10 min. */
void mh_deliv_refused(bool owner, int64_t id, unsigned channel, int64_t now_ms);
void mh_deliv_accepted(bool owner, int64_t id, unsigned channel);
/* Refusées de ce canal, la plus anciennement refusée d'abord. */
size_t mh_deliv_refusals(int64_t now_ms, bool owner, unsigned channel, int64_t *out, size_t max);
void mh_deliv_reset(void);

#define MH_CH_WEBHOOK 1u
#define MH_CH_TELEGRAM 2u
#define MH_CH_MAIL 4u

#endif
