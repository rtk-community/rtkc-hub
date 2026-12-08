/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster vus du hub, en lecture seule : voir castreg.h.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "castreg.h"

static const char *const NOMS[MH_CASTREG_NFICHIERS] = {"sourcetable.dat", "source.auth", "blocklist"};

void mh_castreg_fichiers(const char *dir, mh_castreg_entree *e)
{
	for (size_t i = 0; i < MH_CASTREG_NFICHIERS; i++) {
		mh_castreg_fichier *f = &e->fichiers[i];
		*f = (mh_castreg_fichier){.nom = NOMS[i]};
		char p[4096];
		struct stat st;
		int n = dir ? snprintf(p, sizeof p, "%s/%s", dir, NOMS[i]) : -1;
		if (n < 0 || (size_t)n >= sizeof p || stat(p, &st) != 0 || !S_ISREG(st.st_mode))
			continue;
		f->present = true;
		f->modifie = st.st_mtim.tv_sec;
		f->modifie_ms = st.st_mtim.tv_nsec / 1000000;
		f->octets = (int64_t)st.st_size;
	}
}

bool mh_castreg_date(time_t t, long ms, char out[32])
{
	struct tm tm;
	if (ms < 0 || ms > 999 || !gmtime_r(&t, &tm) || tm.tm_year + 1900 < 0 || tm.tm_year + 1900 > 9999)
		return false;
	int n = snprintf(out, 32, "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ", tm.tm_year + 1900, tm.tm_mon + 1,
			 tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
	return n > 0 && n < 32;
}

static json_t *date_ou_null(const mh_castreg_fichier *f)
{
	char d[32];
	return f->present && mh_castreg_date(f->modifie, f->modifie_ms, d) ? json_string(d) : json_null();
}

static json_t *chaine_ou_null(const char *s)
{
	return s && *s ? json_string(s) : json_null();
}

/* Un réglage : valeur en service, choix recommandé, d'où vient la valeur. */
static int reglage(json_t *liste, json_t *diff, const char *cle, const char *variable, const char *actuel,
		   const char *recommande, bool par_env)
{
	if (json_array_append_new(liste, json_pack("{s:s, s:s, s:s, s:s, s:s, s:b}", "key", cle, "variable",
						   variable, "current", actuel, "recommended", recommande,
						   "source", par_env ? "env" : "default", "editable", 0)) != 0)
		return -1;
	if (strcmp(actuel, recommande) != 0 &&
	    json_array_append_new(diff, json_pack("{s:s, s:s, s:s, s:s}", "key", cle, "variable", variable,
						  "current", actuel, "recommended", recommande)) != 0)
		return -1;
	return 0;
}

json_t *mh_castreg_vue(const mh_castreg_entree *e)
{
	const char *hachage = e->hashed_auth ? "sha512" : "off";
	json_t *fichiers = json_array(), *reglages = json_array(), *diff = json_array();
	json_t *v = nullptr;
	if (!fichiers || !reglages || !diff)
		goto mauvais;
	for (size_t i = 0; i < MH_CASTREG_NFICHIERS; i++) {
		const mh_castreg_fichier *f = &e->fichiers[i];
		if (json_array_append_new(fichiers,
					  json_pack("{s:s, s:b, s:o, s:o}", "name", f->nom ? f->nom : "", "present",
						    f->present, "updated_at", date_ou_null(f), "bytes",
						    f->present ? json_integer(f->octets) : json_null())) != 0)
			goto mauvais;
	}
	if (reglage(reglages, diff, "auth_hash", "CASTER_AUTH_HASH", hachage, "sha512", e->auth_env != nullptr) != 0)
		goto mauvais;
	uint16_t pp = e->has_public_port ? e->public_port : e->caster_port;
	v = json_pack("{s:b, s:o, s:O, s:[{s:s, s:o, s:i, s:s, s:b}, {s:s, s:o, s:i, s:s, s:b},"
		      " {s:s, s:o, s:i, s:s, s:n}], s:{s:s, s:o}, s:{s:s}, s:O, s:O}",
		      "editable", 0, "sourcetable_at", date_ou_null(&e->fichiers[0]), "files", fichiers, "ports",
		      "role", "ntrip", "host", chaine_ou_null(e->caster_host), "port", (int)e->caster_port, "setting",
		      "CASTER_PORT", "tls", 0, "role", "admin", "host", chaine_ou_null(e->caster_host), "port",
		      (int)e->adm_port, "setting", "CASTER_ADM_PORT",
		      "tls", 0, "role", "public", "host", chaine_ou_null(e->public_host), "port", (int)pp, "setting",
		      e->has_public_port ? "HUB_PUBLIC_CASTER_PORT" : "CASTER_PORT", "tls", "current", "auth_hash",
		      hachage, "public_host", chaine_ou_null(e->public_host), "recommended", "auth_hash", "sha512",
		      "settings", reglages, "diff", diff);
mauvais:
	json_decref(fichiers);
	json_decref(reglages);
	json_decref(diff);
	return v;
}
