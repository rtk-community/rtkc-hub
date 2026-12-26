/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Seuils d'alerte réglés par l'environnement (voir alertes_seuils.h). Propre au hub C.
 */
#include <string.h>

#include "alertes_seuils.h"
#include "text.h"

static const mh_seuil_env TABLE[] = {
	{"flux", "silent_after_s", "ALERT_SILENT_AFTER_S", "s", 60, false, 0, 0},
	{"flux", "latency_warn_ms", "ALERT_LATENCY_MS", "ms", 2000, false, 0, 0},
	{"flux", "position_warn_m", "ALERT_POSITION_M", "m", 0.05, false, 0, 0},
	{"flux", "crc_ratio_warn", "", "part", 0.01, false, 0, 0},
	{"flux", "score_min", "", "points", 50, false, 0, 0},
	{"flux", "bench_spread_m", "", "m", 0.05, false, 0, 0},
	{"controle", "first_frame_warn_ms", "SERVICE_PROBE_FIRST_FRAME_MS", "ms", 5000, true, 100, 120000},
	{"controle", "latency_warn_ms", "SERVICE_PROBE_LATENCY_MS", "ms", 2000, true, 100, 600000},
	{"controle", "min_sats", "SERVICE_PROBE_MIN_SATS", "satellites", 8, true, 0, 200},
	{"controle", "raise_after", "SERVICE_PROBE_RAISE_AFTER", "mesures", 3, true, 1, 100},
	{"controle", "resolve_after", "SERVICE_PROBE_RESOLVE_AFTER", "mesures", 2, true, 1, 100},
	/* Sans variable : valeurs fixes du programme (la source de chacune est dans
	 * tools/essai_alertes_seuils_table.py, qui la relit). */
	{"controle", "crc_ratio_warn", "", "part", 0.01, false, 0, 0},
	{"surveillance", "offline_min_s", "", "s", 600, false, 0, 0},
	{"surveillance", "rtk_ppp_disagree_s", "", "s", 600, false, 0, 0},
	{"surveillance", "jump_m", "", "m", 0.03, false, 0, 0},
	{"surveillance", "adoption_wait_s", "", "s", 300, false, 0, 0},
	{"surveillance", "common_ratio", "", "part", 0.3, false, 0, 0},
	{"serveur", "caster_failures", "", "essais", 2, false, 0, 0},
	{"serveur", "relay_stalled_s", "", "s", 300, false, 0, 0},
	{"serveur", "ginan_silent_s", "", "s", 1800, false, 0, 0},
	{"serveur", "offsite_backup_h", "", "h", 72, false, 0, 0}, /* sauf BACKUP_OFFSITE_MAX_HOURS (backup.conf du serveur) */
	{"serveur", "temp_c", "", "°C", 80, false, 0, 0},
	{"serveur", "disk_used_pct", "", "%", 90, false, 0, 0},
	{"serveur", "mem_used_pct", "", "%", 92, false, 0, 0},
	{"serveur", "volume_warn_pct", "", "%", 90, false, 0, 0},
	{"serveur", "volume_crit_pct", "", "%", 95, false, 0, 0},
	{"serveur", "agent_silent_s", "", "s", 600, false, 0, 0},
	{"serveur", "qc_stalled_s", "", "s", 300, false, 0, 0},
	{"serveur", "cert_warn_days", "", "jours", 21, false, 0, 0},
	{"serveur", "cert_crit_days", "", "jours", 7, false, 0, 0},
};

size_t mh_seuils_env_table(const mh_seuil_env **t)
{
	*t = TABLE;
	return sizeof TABLE / sizeof TABLE[0];
}

mh_seuil_etat mh_seuil_controle_lire(const mh_seuil_env *s, const char *brut, uint64_t *valeur)
{
	*valeur = (uint64_t)s->origine;
	if (!brut)
		return MH_SEUIL_ORIGINE;
	size_t a, n;
	mh_trim_unicode(brut, strlen(brut), &a, &n);
	if (!n)
		return MH_SEUIL_ORIGINE;
	const char *p = brut + a, *e = p + n;
	if (*p == '+')
		p++;
	if (p == e)
		return MH_SEUIL_ILLISIBLE;
	uint64_t v = 0;
	for (; p < e; p++) {
		if (*p < '0' || *p > '9')
			return MH_SEUIL_ILLISIBLE;
		if (v > (UINT64_MAX - (uint64_t)(*p - '0')) / 10)
			return MH_SEUIL_ILLISIBLE;
		v = v * 10 + (uint64_t)(*p - '0');
	}
	uint64_t mn = (uint64_t)s->min, mx = (uint64_t)s->max;
	if (v < mn || v > mx) {
		*valeur = v < mn ? mn : mx;
		return MH_SEUIL_BORNE;
	}
	*valeur = v;
	/* docker-compose.yml donne toujours une valeur : égale à celle d'origine, personne n'y a touché. */
	return v == (uint64_t)s->origine ? MH_SEUIL_ORIGINE : MH_SEUIL_REGLE;
}

static const char *etat_nom(mh_seuil_etat e)
{
	switch (e) {
	case MH_SEUIL_ORIGINE:
		return "default";
	case MH_SEUIL_REGLE:
		return "set";
	case MH_SEUIL_BORNE:
		return "clamped";
	case MH_SEUIL_ILLISIBLE:
		return "unreadable";
	case MH_SEUIL_FIXE:
		return "fixed";
	}
	return "unreadable";
}

json_t *mh_seuils_env_json(const mh_seuils_flux *flux, mh_seuils_lookup get, void *ctx)
{
	json_t *items = json_array();
	if (!items)
		return nullptr;
	for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) {
		const mh_seuil_env *s = &TABLE[i];
		mh_seuil_etat e;
		json_t *val;
		if (!*s->variable) {
			e = MH_SEUIL_FIXE;
			val = json_real(s->origine);
		} else if (!s->borne) {
			double v = !strcmp(s->id, "silent_after_s")    ? (double)flux->silent_after_s
				   : !strcmp(s->id, "latency_warn_ms") ? flux->latency_warn_ms
								       : flux->position_warn_m;
			e = v == s->origine ? MH_SEUIL_ORIGINE : MH_SEUIL_REGLE;
			val = json_real(v);
		} else {
			uint64_t v;
			e = mh_seuil_controle_lire(s, get ? get(ctx, s->variable) : nullptr, &v);
			val = e == MH_SEUIL_ILLISIBLE ? json_null() : json_real((double)v);
		}
		json_t *o = json_pack("{s:s, s:s, s:s, s:s, s:f, s:s}", "group", s->groupe, "id", s->id, "variable",
				      s->variable, "unit", s->unite, "default", s->origine, "state", etat_nom(e));
		bool ok = o && val && json_object_set(o, "value", val) == 0;
		json_decref(val);
		if (ok && s->borne)
			ok = json_object_set_new(o, "min", json_real(s->min)) == 0 &&
			     json_object_set_new(o, "max", json_real(s->max)) == 0;
		if (!ok || json_array_append(items, o) != 0) {
			json_decref(o);
			json_decref(items);
			return nullptr;
		}
		json_decref(o);
	}
	json_t *doc = json_object();
	if (!doc || json_object_set(doc, "items", items) != 0) {
		json_decref(doc);
		doc = nullptr;
	}
	json_decref(items);
	return doc;
}
