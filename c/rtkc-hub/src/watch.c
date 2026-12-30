/*
 * Surveillance automatique des bases (crates/hub/src/watch.rs), ordres firmware sans suite
 * (api/receivers.rs : check_stalled), purge et contrôle de vie privée (db.rs). Voir watch.h.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "watch.h"

#include "mh_common.h"

const char *mh_verdict_str(mh_verdict v)
{
	switch (v) {
	case MH_V_OK: return "ok";
	case MH_V_MOVED: return "moved";
	case MH_V_NETWORK: return "network";
	case MH_V_EQUIPMENT: return "equipment";
	case MH_V_SILENT: return "silent";
	case MH_V_UNKNOWN: return "unknown";
	case MH_V_UNCERTAIN: return "uncertain";
	}
	return "unknown";
}

void mh_rs_fixed(mh_buf *out, double v, int prec, bool plus)
{
	if (isnan(v)) {
		mh_buf_puts(out, "NaN");
		return;
	}
	if (isinf(v)) {
		mh_buf_puts(out, v < 0 ? "-inf" : plus ? "+inf" : "inf");
		return;
	}
	mh_buf_putf(out, plus ? "%+.*f" : "%.*f", prec, v);
}

static double unwrap0(mh_optf o)
{
	return o.some ? o.v : 0.0;
}

static void human_duration(mh_buf *b, double s)
{
	if (s < 3600.0) {
		mh_rs_fixed(b, s / 60.0, 0, false);
		mh_buf_puts(b, " min");
	} else if (s < 86400.0) {
		mh_rs_fixed(b, s / 3600.0, 1, false);
		mh_buf_puts(b, " h");
	} else {
		mh_rs_fixed(b, s / 86400.0, 1, false);
		mh_buf_puts(b, " j");
	}
}

static const char *source_label(const char *s)
{
	if (!strcmp(s, "rtk"))
		return "ligne de base RTK";
	if (!strcmp(s, "réseau"))
		return "ajustement du réseau de lignes de base";
	return "PPP";
}

static const char *source_short(const char *s)
{
	if (!strcmp(s, "rtk"))
		return "RTK";
	if (!strcmp(s, "réseau"))
		return "réseau";
	return "PPP";
}

static mh_verdict diagnostiquer(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, double *conf,
		       mh_buf *b, bool publie)
{
	double dh = unwrap0(e->ppp_dh_med), du = unwrap0(e->ppp_du_med), off = unwrap0(e->ppp_off_ratio);
	/* 1. Station muette */
	if (e->silent_s.some && e->silent_s.v > fmax(silent_after_s, 600.0)) {
		const char *cause = e->reconnects_1h >= 3
					    ? (publie ? "connexions répétées avant le silence, cause à vérifier"
						       : "accès internet instable (reconnexions répétées avant le silence)")
					    : "micro-ordinateur, alimentation ou accès internet";
		*conf = 0.8;
		mh_buf_puts(b, "station hors ligne depuis ");
		human_duration(b, e->silent_s.v);
		mh_buf_putf(b, " : %s", cause);
		return MH_V_SILENT;
	}
	/* 2. Antenne déplacée */
	if (e->ppp_n >= 3 && off >= 0.8 && (dh > c->move_warn_m || fabs(du) > c->move_warn_m)) {
		const char *kind = "déplacement";
		if (e->ppp_dh_prev.some) {
			double p = e->ppp_dh_prev.v;
			if (fabs(dh - p) < c->move_warn_m / 2.0)
				kind = "déplacement stable";
			else if (dh > p + c->move_warn_m)
				kind = "déplacement récent (saut)";
		}
		bool crit = dh > c->move_crit_m || fabs(du) > c->move_crit_m;
		*conf = crit ? 0.95 : 0.8;
		mh_buf_putf(b, "antenne déplacée : %s de ", kind);
		mh_rs_fixed(b, dh, 3, false);
		mh_buf_puts(b, " m (horizontal) / ");
		mh_rs_fixed(b, du, 3, true);
		mh_buf_putf(b, " m (vertical) par %s", source_label(e->pos_source));
		return MH_V_MOVED;
	}
	if (e->pos1005_dev_m.some && e->pos1005_dev_m.v > 0.5 && e->ppp_n == 0) {
		*conf = 0.6;
		mh_buf_puts(b, "position déclarée (RTCM 1005) à ");
		mh_rs_fixed(b, e->pos1005_dev_m.v, 2, false);
		mh_buf_puts(b, " m de la référence : antenne déplacée ou nouvelle coordonnée");
		return MH_V_MOVED;
	}
	/* 3. Liaison de la base */
	double crc = unwrap0(e->crc_ratio);
	bool lat_bad = false;
	if (e->latency_ms.some && e->latency_ms_24h.some) {
		double l = e->latency_ms.v, u = e->latency_ms_24h.v;
		lat_bad = l > 2000.0 || (u > 0.0 && l > 3.0 * u && l > 500.0);
	} else if (e->latency_ms.some) {
		lat_bad = e->latency_ms.v > 2000.0;
	}
	if ((e->reconnects_1h >= 4 || lat_bad) && crc < 0.005) {
		/* Le compteur inclut la première connexion et les redémarrages des deux côtés.
		 * La latence ne localise pas davantage le problème. */
		mh_buf_puts(b, publie ? "liaison instable, cause à vérifier — " : "accès internet dégradé : ");
		if (e->reconnects_1h >= 4)
			mh_buf_putf(b, "%" PRId64 " %s en une heure", e->reconnects_1h,
				    publie ? "connexions" : "reconnexions");
		if (lat_bad) {
			if (e->reconnects_1h >= 4)
				mh_buf_puts(b, ", ");
			mh_buf_puts(b, "latence ");
			mh_rs_fixed(b, unwrap0(e->latency_ms), 0, false);
			mh_buf_puts(b, " ms (habituellement ");
			mh_rs_fixed(b, unwrap0(e->latency_ms_24h), 0, false);
			mh_buf_puts(b, " ms)");
		}
		*conf = e->reconnects_1h >= 4 && lat_bad ? 0.85 : 0.65;
		return MH_V_NETWORK;
	}
	/* 4. Équipement */
	double gaps = unwrap0(e->epoch_gap_ratio);
	bool sats_drop = e->sats.some && e->sats_24h.some && e->sats_24h.v >= 8.0 && e->sats.v < 0.6 * e->sats_24h.v;
	if (crc >= 0.01 || gaps >= 0.2 || sats_drop) {
		int parts = 0;
		mh_buf_puts(b, "équipement : ");
		if (crc >= 0.01) {
			mh_rs_fixed(b, crc * 100.0, 1, false);
			mh_buf_puts(b, " % de trames corrompues (câble ou liaison série du récepteur)");
			parts++;
		}
		if (gaps >= 0.2) {
			if (parts++)
				mh_buf_puts(b, ", ");
			mh_rs_fixed(b, gaps * 100.0, 0, false);
			mh_buf_puts(b, " % d'époques manquantes (récepteur ou micro-ordinateur saturé)");
		}
		if (sats_drop) {
			if (parts++)
				mh_buf_puts(b, ", ");
			mh_rs_fixed(b, unwrap0(e->sats), 0, false);
			mh_buf_puts(b, " satellites contre ");
			mh_rs_fixed(b, unwrap0(e->sats_24h), 0, false);
			mh_buf_puts(b, " habituellement (antenne, câble d'antenne ou masque)");
		}
		*conf = parts > 1 ? 0.8 : 0.6;
		return MH_V_EQUIPMENT;
	}
	if (!e->silent_s.some && e->ppp_n == 0 && !e->sats.some) {
		*conf = 0.0;
		mh_buf_puts(b, "pas assez d'observations (QC ou PPP inactifs)");
		return MH_V_UNKNOWN;
	}
	*conf = 0.9;
	if (e->ppp_n > 0) {
		mh_buf_putf(b, "stable : écart %s ", source_short(e->pos_source));
		mh_rs_fixed(b, dh, 3, false);
		mh_buf_puts(b, " m (horizontal) / ");
		mh_rs_fixed(b, du, 3, true);
		mh_buf_puts(b, " m (vertical)");
	} else {
		mh_buf_puts(b, "flux régulier, pas de signe de déplacement");
	}
	return MH_V_OK;
}

mh_verdict mh_diagnose(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, double *conf,
		       mh_buf *b)
{
	return diagnostiquer(e, c, silent_after_s, conf, b, false);
}

/* ---- « Ne peut pas juger », PROPRE AU HUB C (voir watch.h) ---- */

mh_watch_incertitude mh_watch_incertitude_de(const mh_evidence *e, const mh_watch_config *c)
{
	if (e->ppp_n <= 0)
		return MH_WI_SANS_POSITION;
	if (e->ppp_n < MH_WI_SOLUTIONS_MIN)
		return MH_WI_PEU_SOLUTIONS;
	double dh = unwrap0(e->ppp_dh_med), du = unwrap0(e->ppp_du_med), off = unwrap0(e->ppp_off_ratio);
	/* Écart médian au-delà du seuil d'alerte, mais trop peu de solutions au-delà pour la règle
	 * « antenne déplacée » : ni déplacée, ni stable. */
	bool mediane_hors = dh > c->move_warn_m || fabs(du) > c->move_warn_m;
	if (mediane_hors && off < MH_WI_PART_MIN)
		return MH_WI_PARTAGE;
	/* L'inverse : écart médian sous le seuil, alors que la part de solutions au-delà suffirait à la
	 * règle « antenne déplacée » (les unes hors seuil à l'horizontale, les autres à la verticale). */
	if (!mediane_hors && off >= MH_WI_PART_MIN)
		return MH_WI_DISPERSE;
	return MH_WI_JUGE;
}

static mh_verdict avec_incertitude(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, bool incertain,
			 double *conf, mh_buf *b, bool publie)
{
	mh_verdict v = diagnostiquer(e, c, silent_after_s, conf, b, publie);
	if (!incertain || v != MH_V_OK)
		return v;
	mh_watch_incertitude w = mh_watch_incertitude_de(e, c);
	if (w == MH_WI_JUGE)
		return v;
	double dh = unwrap0(e->ppp_dh_med), du = unwrap0(e->ppp_du_med);
	/* Source « réseau » : ppp_off_ratio n'est pas une part de solutions, mais 1 si le contrôle du
	 * réseau dit « déplacée » et 0 sinon (watch_db.c). La raison ne parle donc pas de pourcentage. */
	bool reseau = !strcmp(e->pos_source, "réseau");
	mh_buf_reset(b);
	*conf = 0.0;
	switch (w) {
	case MH_WI_SANS_POSITION:
		mh_buf_puts(b, "ne peut pas juger : flux régulier, mais aucune position assez précise n'a été calculée "
			       "(PPP, RTK ou réseau)");
		break;
	case MH_WI_PEU_SOLUTIONS:
		mh_buf_putf(b, "ne peut pas juger : %" PRId64 " solution(s) %s seulement, il en faut %d au moins (écart ",
			    e->ppp_n, source_short(e->pos_source), (int)MH_WI_SOLUTIONS_MIN);
		mh_rs_fixed(b, dh, 3, false);
		mh_buf_puts(b, " m (horizontal) / ");
		mh_rs_fixed(b, du, 3, true);
		mh_buf_puts(b, " m (vertical))");
		break;
	case MH_WI_PARTAGE:
		mh_buf_putf(b, "ne peut pas juger : écart %s ", source_short(e->pos_source));
		mh_rs_fixed(b, dh, 3, false);
		mh_buf_puts(b, " m (horizontal) / ");
		mh_rs_fixed(b, du, 3, true);
		if (reseau) {
			mh_buf_puts(b, " m (vertical) au-delà du seuil, mais le contrôle du réseau ne dit pas que "
				       "l'antenne a bougé");
			break;
		}
		mh_buf_puts(b, " m (vertical) au-delà du seuil, mais pour ");
		mh_rs_fixed(b, unwrap0(e->ppp_off_ratio) * 100.0, 0, false);
		mh_buf_puts(b, " % des solutions seulement (il en faut ");
		mh_rs_fixed(b, MH_WI_PART_MIN * 100.0, 0, false);
		mh_buf_puts(b, " %)");
		break;
	case MH_WI_DISPERSE:
		mh_buf_putf(b, "ne peut pas juger : écart %s ", source_short(e->pos_source));
		mh_rs_fixed(b, dh, 3, false);
		mh_buf_puts(b, " m (horizontal) / ");
		mh_rs_fixed(b, du, 3, true);
		if (reseau) {
			mh_buf_puts(b, " m (vertical) sous le seuil, alors que le contrôle du réseau dit que "
				       "l'antenne a bougé");
			break;
		}
		mh_buf_puts(b, " m (vertical) sous le seuil, mais ");
		mh_rs_fixed(b, unwrap0(e->ppp_off_ratio) * 100.0, 0, false);
		mh_buf_puts(b, " % des solutions au-delà");
		break;
	case MH_WI_JUGE:
		break;
	}
	return MH_V_UNCERTAIN;
}

mh_verdict mh_diagnose_c(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, bool incertain,
			 double *conf, mh_buf *b)
{
	return avec_incertitude(e, c, silent_after_s, incertain, conf, b, false);
}

mh_verdict mh_diagnose_publie(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, bool incertain,
			 double *conf, mh_buf *b)
{
	return avec_incertitude(e, c, silent_after_s, incertain, conf, b, true);
}

bool mh_watch_alerte_gardee(mh_verdict verdict, mh_verdict alerte)
{
	return verdict == MH_V_UNCERTAIN && alerte == MH_V_MOVED;
}

bool mh_watch_incertain_lire(const char *txt, size_t n, bool *actif)
{
	*actif = false;
	if (!txt || n == 0 || n > 256 || memchr(txt, '\0', n))
		return false;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, nullptr);
	const json_t *a = json_object_get(v, "enabled");
	bool ok = json_is_boolean(a);
	if (ok)
		*actif = json_is_true(a);
	json_decref(v);
	return ok;
}

/* ---- Evidence en JSON (serde_json::to_value : clés triées) ---- */

static void j_key(mh_buf *b, bool *first, const char *k)
{
	mh_buf_puts(b, *first ? "{\"" : ",\"");
	*first = false;
	mh_buf_puts(b, k);
	mh_buf_puts(b, "\":");
}

static void j_optf(mh_buf *b, bool *first, const char *k, mh_optf o)
{
	j_key(b, first, k);
	if (o.some)
		mh_json_put_f64(o.v, b);
	else
		mh_buf_puts(b, "null");
}

static void j_str(mh_buf *b, bool *first, const char *k, const char *s)
{
	j_key(b, first, k);
	json_t *v = json_string(s);
	if (!v || mh_json_dump(v, b) != 0)
		mh_buf_puts(b, "\"\"");
	json_decref(v);
}

void mh_evidence_json(const mh_evidence *e, mh_buf *b)
{
	bool f = true;
	/* ordre alphabétique (BTreeMap de serde_json::Value) */
	j_optf(b, &f, "crc_ratio", e->crc_ratio);
	j_optf(b, &f, "epoch_gap_ratio", e->epoch_gap_ratio);
	j_optf(b, &f, "latency_ms", e->latency_ms);
	j_optf(b, &f, "latency_ms_24h", e->latency_ms_24h);
	j_str(b, &f, "origin", e->origin);
	j_optf(b, &f, "pos1005_dev_m", e->pos1005_dev_m);
	j_str(b, &f, "pos_source", e->pos_source);
	j_optf(b, &f, "ppp_dh_med", e->ppp_dh_med);
	j_optf(b, &f, "ppp_dh_prev", e->ppp_dh_prev);
	j_optf(b, &f, "ppp_du_med", e->ppp_du_med);
	j_key(b, &f, "ppp_n");
	mh_buf_putf(b, "%" PRId64, e->ppp_n);
	j_optf(b, &f, "ppp_off_ratio", e->ppp_off_ratio);
	j_key(b, &f, "reconnects_1h");
	mh_buf_putf(b, "%" PRId64, e->reconnects_1h);
	j_optf(b, &f, "sats", e->sats);
	j_optf(b, &f, "sats_24h", e->sats_24h);
	j_optf(b, &f, "silent_s", e->silent_s);
	j_str(b, &f, "state", e->state);
	mh_buf_putc(b, '}');
}

