/*
 * Tâches de fond du hub (crates/hub/src/poller.rs), programme mh-poller (poller_main.c) :
 *   - toutes les 5 s : collecte des sessions du caster (/net) : sessions, trafic par minute,
 *     dernière présence des bases, règles par adresse des rovers, alerte « caster:down » ;
 *   - toutes les 60 s : sourcetables (/sourcetables : bases proxy), positions 1005 (/rtcm),
 *     castercfg::sync (rechargement retenté s'il est en attente), bases locales muettes,
 *     surveillance des services du hub.
 *
 * Suivi des rovers clients (rover_watch.rs : RoverWatch::observe, module rovers.c) à chaque
 * collecte. À la minute aussi (étape 3d) : agent réseau (fleet::tick, fleet.c), surveillance
 * automatique (watch::run_once, watch.c), ordres firmware sans suite (receivers::check_stalled).
 * Le diagnostic des bases reçoit le mode commun du tour après le contrôle des bases muettes.
 * Un fil séparé en est le seul consommateur. Une des huit connexions lui est réservée.
 * Toutes les 10 s : notifications (alerts::dispatch, notify.c) ; toutes les heures : purge et
 * contrôle de vie privée.
 */
#ifndef MH_POLLER_H
#define MH_POLLER_H

#include "castreg_muette.h"
#include <stdint.h>
#include "hote_muette.h"

#include "compat.h"
#include "config.h"
#include "db.h"
#include "rovers.h"
#include "fleet.h"

typedef struct {
	int64_t id, rx, tx;
	bool occupe;
} mh_prev_bytes;

typedef struct {
	char **ips; /* adresses signalées au tour précédent */
	size_t n;
	bool synced; /* absent du HashMap du Rust tant que faux */
} mh_ip_flags;

/* rover_watch::Watched : une session client suivie (par numéro de session du caster). */
typedef struct mh_watched mh_watched;

typedef struct {
	const mh_config *cfg;
	struct mh_db_pool *pool;
	mh_prev_bytes *prev; /* table de hachage des octets par session du caster */
	size_t nprev, capprev;
	unsigned failures;
	bool caster_vu; /* relevé réussi depuis le démarrage : « caster:down » d'avant est close */
	bool positions_nettoyees;
	mh_ip_flags multi, reco; /* « sessions_multiples », « reconnexions » */
	int64_t last_reconnect_check_ms;
	int64_t debut_hote_ms;
	bool horloge_hote;
	int64_t qc_deadline_ms; /* Grâce en mémoire (écart voulu avec le Rust, issue #163) : un redémarrage du poller redonne cinq minutes si le QC est vide. */
	mh_watched **rv; /* RoverWatch.rovers */
	size_t nrv, caprv;
	int virt_last; /* état du dernier relevé de /virtual (virtuels.c, propre au C), -1 au départ */
	mh_muette muette; /* sources muettes suivies (castreg_muette.h, propre au C) */
	double near_alerte_km;
	uint32_t rc_coupes; /* contrôles des rovers coupés (rover_controles.h, propre au C), relus à chaque tour */
} mh_poller;

void mh_poller_init(mh_poller *p, const mh_config *cfg, struct mh_db_pool *pool);
void mh_poller_free(mh_poller *p);

/* Un tour de chaque boucle : 0, ou -1 (message dans err, journalisé par l'appelant). */
NODISCARD int mh_poll_sessions(mh_poller *p, char *err, size_t el);
NODISCARD int mh_poll_tables(mh_poller *p, char *err, size_t el);
/* Le reste de la boucle de 60 s, après poll_tables (sync, bases muettes, services). */
void mh_poll_minute(mh_poller *p);
/* Transfert du mode commun du tour au fil de surveillance. */
bool mh_poll_minute_mode(mh_poller *p, mh_common_mode *mode);
void mh_poll_surveillance(mh_poller *p, const mh_common_mode *mode, bool (*interrompre)(void));
/* Boucle de l'heure : db::purge puis db::privacy_check (alerte « privacy:rovers »). */
void mh_poll_hour(mh_poller *p);
/* pairing::expire, chaque seconde (pairing::spawn_expiry). */
void mh_pairing_expire(mh_poller *p);

void mh_check_agent(mh_poller *p, mh_db *db);
/* Alerte critique « host:reserve:<disque> » : un disque qui porte des données du hub est sous la
 * réserve (disque_reserve.h). Dossiers du hub mesurés ici, base et sauvegardes par l'agent. */
void mh_check_disques(mh_poller *p, mh_db *db);
void mh_check_hub_services(mh_poller *p, mh_db *db);
/* Règle de l'alerte « hub:qc_stalled » : celle du Rust, plus 5 minutes de grâce tant que le QC n'a
 * rien écrit (écart voulu, issue #163). */
bool mh_qc_stalled(mh_poller *p, int64_t monitored, int64_t alive, bool has_qc, double age_s, int64_t now_ms);

/* Fonctions pures (essais, fuzzing) */
/* Instant UTC : secondes depuis 1970 et nanosecondes (0 à 999 999 999 ; une seconde
 * intercalaire est lue 59,999999999, comme horodate). */
typedef struct {
	int64_t s, ns;
} mh_instant;
/* Horodate::parse_from_rfc3339 (formats de chrono 0.4.45) : 0 et l'instant, ou -1. */
NODISCARD int mh_rfc3339(const char *s, size_t n, mh_instant *out);
/* Microsecondes depuis 1970 envoyées par sqlx pour cet instant (troncature de chrono). */
int64_t mh_instant_us(mh_instant t);
/* Horodatage texte de PostgreSQL (« 2026-11-20 03:03:00.123456+00 ») en microsecondes. */
NODISCARD int mh_pg_ts_us(const char *s, int64_t *us);
/* poller::record_position : position reçue gardée si elle a bougé de plus d'un centimètre, et
 * prise comme référence d'une base qui n'en a pas. 0, ou -1 et l'erreur. */
NODISCARD int mh_record_position(mh_db *db, const char *mp, const char *source, double x, double y, double z,
				 char *err, size_t el);
/* poller::session_kind */
const char *mh_session_kind(const char *kind, size_t kl, const char *ua, size_t ual, bool has_ua,
			    const char *mp, size_t mpl, bool has_mp, const char *user, size_t ul);
/* gnss_codec::geo::ecef_to_llh (degrés, mètres) */
void mh_ecef_to_llh(double x, double y, double z, double *lat, double *lon, double *h);
/* ntrip::parse_str_line : identifiant, réseau, pays (vides si la ligne n'est pas une STR). */
void mh_str_fields(const char *line, size_t n, mh_buf *identifier, mh_buf *network, mh_buf *country);

#endif
