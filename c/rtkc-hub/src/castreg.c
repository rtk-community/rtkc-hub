/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster vus du hub, en lecture seule : voir castreg.h.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "castreg.h"

static const char *const NOMS[MH_CASTREG_NFICHIERS] = {"sourcetable.dat", "source.auth", "blocklist", "rover.auth"};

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

const char *mh_castreg_yaml_raison(int etat)
{
	switch (etat) {
	case MH_CASTREG_YAML_NON_REGLE: return "caster_yaml_unset";
	case MH_CASTREG_YAML_ILLISIBLE: return "caster_yaml_unreadable";
	case MH_CASTREG_YAML_BALISES: return "caster_yaml_markers_missing";
	case MH_CASTREG_YAML_TLS_DIR: return "caster_tls_dir_invalid";
	case MH_CASTREG_YAML_LECTURE: return "caster_yaml_readonly";
	default: return nullptr;
	}
}

/* Choix proposé : {value, available, reason}. `valeur` est pris. */
static int choix(json_t *liste, json_t *valeur, bool dispo, const char *raison)
{
	json_t *o = json_pack("{s:o, s:b, s:o}", "value", valeur, "available", dispo, "reason",
			      raison ? json_string(raison) : json_null());
	return o ? json_array_append_new(liste, o) : -1;
}

/* Le choix recommandé de `r` peut-il être en service sur ce hub ? */
static bool reco_dispo(const json_t *r)
{
	const json_t *reco = json_object_get(r, "recommended");
	size_t i;
	const json_t *c;
	json_array_foreach(json_object_get(r, "choices"), i, c)
		if (json_equal(json_object_get(c, "value"), reco))
			return json_is_true(json_object_get(c, "available"));
	return false;
}

/* Range un réglage dans la liste, et dans diff / to_apply selon sa valeur. Prend `r`. */
static int ranger(json_t *liste, json_t *diff, json_t *appl, json_t *r)
{
	if (!r)
		return -1;
	const json_t *cur = json_object_get(r, "current"), *reco = json_object_get(r, "recommended");
	bool differe = !json_is_null(cur) && !json_equal(cur, reco) && reco_dispo(r);
	const char *var = json_string_value(json_object_get(r, "variable"));
	int rc = 0;
	if (differe) {
		json_t *d = json_pack("{s:O, s:O, s:O, s:O}", "key", json_object_get(r, "key"), "tab",
				      json_object_get(r, "tab"), "current", cur, "recommended", reco);
		if (d && var)
			rc |= json_object_set_new(d, "variable", json_string(var));
		rc |= d ? json_array_append_new(diff, d) : -1;
		if (json_is_true(json_object_get(r, "editable")))
			rc |= json_array_append_new(appl, json_pack("{s:O, s:O, s:O, s:O}", "key",
								    json_object_get(r, "key"), "tab",
								    json_object_get(r, "tab"), "current", cur,
								    "recommended", reco));
	}
	rc |= json_array_append_new(liste, r);
	return rc ? -1 : 0;
}

static json_t *date_ou_null2(bool connu, time_t t, long ms)
{
	char d[32];
	return connu && mh_castreg_date(t, ms, d) ? json_string(d) : json_null();
}

/* Les réglages modifiables, dans l'ordre des onglets. */
static int reglages_modifiables(const mh_castreg_entree *e, json_t *liste, json_t *diff, json_t *appl)
{
	json_t *c;
	/* Ports d'écoute : bloc balisé de caster.yaml, lu au prochain redémarrage du caster. */
	bool yaml = e->yaml_etat == MH_CASTREG_YAML_LU;
	/* Lu sans pouvoir l'écrire : la valeur en service est montrée, le réglage reste éteint. */
	bool lu = yaml || e->yaml_etat == MH_CASTREG_YAML_LECTURE;
	const char *ry = mh_castreg_yaml_raison(e->yaml_etat);
	if (!(c = json_array()) || choix(c, json_string("2101"), true, nullptr) ||
	    choix(c, json_string("443"), e->tls_present, e->tls_present ? nullptr : "tls_files_missing") ||
	    choix(c, json_string("both"), e->tls_present, e->tls_present ? nullptr : "tls_files_missing"))
		goto mauvais;
	const char *pn = mh_castreg_ports_nom(e->ports);
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:o, s:s, s:s, s:b, s:o, s:s, s:o, s:o}", "key", "ports", "tab", "ports",
			     "current", lu && pn ? json_string(pn) : json_null(), "recommended", "both", "source",
			     lu ? "caster_yaml" : "none", "editable", yaml, "reason",
			     ry ? json_string(ry) : json_null(), "applies", "caster_restart", "choices", c,
			     "written_at", e->reg.ports_ecrit[0] ? json_string(e->reg.ports_ecrit) : json_null())))
		return -1;
	/* Certificat du port chiffré : fichier fourni ; l'automatique (production) reste éteint. Sans
	 * fichier du certificat, aucun choix n'est en service (current null) et « fichier fourni » est
	 * éteint avec sa raison : la page ne coche pas un fichier qui n'existe pas. */
	char d[32];
	json_t *exp = e->cert_etat == 0 && mh_castreg_date(e->cert_expire, 0, d) ? json_string(d) : json_null();
	if (!(c = json_array()) || choix(c, json_string("auto"), false, "production_certificate_off") ||
	    choix(c, json_string("file"), e->tls_present, e->tls_present ? nullptr : "tls_files_missing")) {
		json_decref(exp);
		goto mauvais;
	}
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:o, s:s, s:s, s:b, s:n, s:s, s:o, s:{s:s, s:b, s:o, s:o}}", "key",
			     "certificate", "tab", "ports", "current", e->tls_present ? json_string("file") : json_null(),
			     "recommended", "auto", "source",
			     "files", "editable", 0, "reason", "applies", "caster_restart", "choices", c, "file",
			     "dir", e->tls_dir ? e->tls_dir : "", "present", e->tls_present, "not_after", exp,
			     "error",
			     e->cert_etat == 1 ? json_string("tls_files_missing")
			     : e->cert_etat == 2 ? json_string("certificate_unreadable")
						 : json_null())))
		return -1;
	/* Versions NTRIP : aucune clé connue ne les règle ; 1.0 et 2.0 d'après la documentation. */
	if (!(c = json_array()) || choix(c, json_string("all"), true, nullptr) ||
	    choix(c, json_string("2.0"), false, "no_caster_key"))
		goto mauvais;
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:s, s:s, s:s, s:b, s:s, s:s, s:o}", "key", "ntrip_versions", "tab", "ports",
			     "current", "all", "recommended", "all", "source", "documentation", "editable", 0,
			     "reason", "no_caster_key", "applies", "none", "choices", c)))
		return -1;
	/* Mots de passe faux : connexions des comptes du hub. */
	mh_mdp m = e->reg.mots_de_passe == MH_MDP_DEFAUT ? MH_MDP_PROGRESSIF : e->reg.mots_de_passe;
	if (!(c = json_array()) || choix(c, json_string("never"), true, nullptr) ||
	    choix(c, json_string("progressive"), true, nullptr) ||
	    choix(c, json_string("block_15min_10"), true, nullptr))
		goto mauvais;
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:s, s:s, s:s, s:b, s:n, s:s, s:o}", "key", "wrong_passwords", "tab", "acces",
			     "current", mh_castreg_mdp_nom(m), "recommended", "block_15min_10", "source",
			     e->reg.mots_de_passe == MH_MDP_DEFAUT ? "default" : "setting", "editable", 1, "reason",
			     "applies", "now", "choices", c)))
		return -1;
	/* Double authentification : réglage, sinon HUB_MFA. */
	const char *mf = e->reg.mfa != MH_MFA_DEFAUT ? mh_castreg_mfa_nom(e->reg.mfa)
			 : e->mfa_env && !strcmp(e->mfa_env, "required") ? "required"
									 : "optional";
	if (!(c = json_array()) || choix(c, json_string("optional"), true, nullptr) ||
	    choix(c, json_string("staff"), true, nullptr) ||
	    (!strcmp(mf, "required") && choix(c, json_string("required"), false, "env_variable")))
		goto mauvais;
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:b, s:n, s:s, s:o}", "key", "mfa", "tab", "acces",
			     "variable", "HUB_MFA", "current", mf, "recommended", "staff", "source",
			     e->reg.mfa != MH_MFA_DEFAUT ? "setting" : "env", "editable", 1, "reason", "applies",
			     "now", "choices", c)))
		return -1;
	/* Source muette : seuil de l'alerte des bases locales (mh-poller), et délai de la coupure si
	 * elle est choisie et permise (castreg_muette.h). */
	bool coupe = e->reg.muette_action == MH_MUETTE_COUPER && e->coupure_permise;
	json_int_t ms = e->reg.muette_s ? e->reg.muette_s : (json_int_t)e->silent_env;
	if (!(c = json_array()) || choix(c, json_integer(60), true, nullptr) ||
	    choix(c, json_integer(30), true, nullptr) ||
	    (ms != 30 && ms != 60 && choix(c, json_integer(ms), false, "env_variable")))
		goto mauvais;
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:s, s:I, s:i, s:s, s:b, s:n, s:s, s:s, s:o}", "key", "silent_source_s",
			     "tab", "limites", "variable", "ALERT_SILENT_AFTER_S", "current", ms, "recommended", 30,
			     "source", e->reg.muette_s ? "setting" : "env", "editable", 1, "reason", "applies",
			     "poller_minute", "action", coupe ? "cut" : "signal", "choices", c)))
		return -1;
	/* Que faire d'une source muette : signaler (défaut) ; couper, ÉTEINT sans HUB_CASTER_COUPURE_AUTO=1
	 * (accord du propriétaire : coupe des flux réels). « stored » : choix gardé en base. */
	if (!(c = json_array()) || choix(c, json_string("signal"), true, nullptr) ||
	    choix(c, json_string("cut"), e->coupure_permise, e->coupure_permise ? nullptr : "owner_consent_required"))
		goto mauvais;
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:b, s:n, s:s, s:o}", "key", "silent_source_action", "tab",
			     "limites", "variable", "HUB_CASTER_COUPURE_AUTO", "current", coupe ? "cut" : "signal",
			     "stored", mh_castreg_action_nom(e->reg.muette_action), "recommended", "signal", "source",
			     e->reg.muette_action == MH_MUETTE_COUPER ? "setting" : "default", "editable", 1, "reason",
			     "applies", "poller_5s", "choices", c)))
		return -1;
	/* Journal détaillé du caster : adresses entières et positions exactes des rovers. */
	const char *rd = e->detail_permis ? nullptr : "caster_restart_needed";
	if (!(c = json_array()) || choix(c, json_string("off"), true, nullptr) ||
	    choix(c, json_string("24h"), e->detail_permis, rd) ||
	    choix(c, json_string(MH_DETAIL_PERMANENT_NOM), e->detail_permis, rd))
		goto mauvais;
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:s, s:s, s:s, s:b, s:n, s:s, s:o, s:o}", "key", "log_detail", "tab", "acces",
			     "current", mh_castreg_detail_nom(e->detail), "recommended", "off", "source",
			     e->detail != MH_DETAIL_ETEINT ? "setting" : "default", "editable", 1, "reason", "applies",
			     "poller_minute", "choices", c, "until",
			     e->detail == MH_DETAIL_24H ? json_string(e->reg.detail_fin) : json_null())))
		return -1;
	/* Retrait du signal GPS L2 P(Y) des bases UM980 en présence de L2C. */
	if (!(c = json_array()) || choix(c, json_string("off"), true, nullptr) ||
	    choix(c, json_string("on"), e->l2_permis, e->l2_permis ? nullptr : "caster_restart_needed"))
		goto mauvais;
	if (ranger(liste, diff, appl,
		   json_pack("{s:s, s:s, s:s, s:s, s:s, s:b, s:s?, s:s, s:o}", "key", "gps_l2_correction", "tab", "limites",
			     "current", mh_castreg_l2_nom(e->reg.l2), "recommended", "off", "source",
			     e->reg.l2 ? "setting" : "default", "editable", 1, "reason",
			     e->reg.l2 && !e->l2_permis ? "caster_restart_needed" : nullptr, "applies", "poller_minute",
			     "choices", c)))
		return -1;
	return 0;
mauvais:
	json_decref(c);
	return -1;
}

/* Un réglage : valeur en service, choix recommandé, d'où vient la valeur. */
static int reglage(json_t *liste, json_t *diff, json_t *appl, const char *cle, const char *variable,
		   const char *actuel, const char *recommande, bool par_env)
{
	json_t *c = json_array();
	if (!c || choix(c, json_string("sha512"), true, nullptr) || choix(c, json_string("off"), true, nullptr)) {
		json_decref(c);
		return -1;
	}
	return ranger(liste, diff, appl,
		      json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:b, s:s, s:s, s:o}", "key", cle, "tab", "acces",
				"variable", variable, "current", actuel, "recommended", recommande, "source",
				par_env ? "env" : "default", "editable", 0, "reason", "env_variable", "applies",
				"hub_restart", "choices", c));
}

json_t *mh_castreg_vue(const mh_castreg_entree *e)
{
	const char *hachage = e->hashed_auth ? "sha512" : "off";
	json_t *fichiers = json_array(), *reglages = json_array(), *diff = json_array(), *appl = json_array();
	json_t *v = nullptr;
	if (!fichiers || !reglages || !diff || !appl)
		goto mauvais;
	for (size_t i = 0; i < MH_CASTREG_NFICHIERS; i++) {
		const mh_castreg_fichier *f = &e->fichiers[i];
		if (json_array_append_new(fichiers,
					  json_pack("{s:s, s:b, s:o, s:o}", "name", f->nom ? f->nom : "", "present",
						    f->present, "updated_at", date_ou_null(f), "bytes",
						    f->present ? json_integer(f->octets) : json_null())) != 0)
			goto mauvais;
	}
	if (reglage(reglages, diff, appl, "auth_hash", "CASTER_AUTH_HASH", hachage, "sha512", e->auth_env != nullptr) != 0 ||
	    reglages_modifiables(e, reglages, diff, appl) != 0)
		goto mauvais;
	uint16_t pp = e->has_public_port ? e->public_port : e->caster_port;
	v = json_pack("{s:b, s:o, s:O, s:[{s:s, s:o, s:i, s:s, s:b}, {s:s, s:o, s:i, s:s, s:b},"
		      " {s:s, s:o, s:i, s:s, s:n}], s:{s:s, s:o}, s:{s:s}, s:O, s:O, s:O, s:o, s:b, s:o}",
		      "editable", 1, "sourcetable_at", date_ou_null(&e->fichiers[0]), "files", fichiers, "ports",
		      "role", "ntrip", "host", chaine_ou_null(e->caster_host), "port", (int)e->caster_port, "setting",
		      "CASTER_PORT", "tls", 0, "role", "admin", "host", chaine_ou_null(e->caster_host), "port",
		      (int)e->adm_port, "setting", "CASTER_ADM_PORT",
		      "tls", 0, "role", "public", "host", chaine_ou_null(e->public_host), "port", (int)pp, "setting",
		      e->has_public_port ? "HUB_PUBLIC_CASTER_PORT" : "CASTER_PORT", "tls", "current", "auth_hash",
		      hachage, "public_host", chaine_ou_null(e->public_host), "recommended", "auth_hash", "sha512",
		      "settings", reglages, "diff", diff, "to_apply", appl, "reloaded_at",
		      date_ou_null2(e->recharge_connu, e->recharge, e->recharge_ms), "settings_unreadable",
		      e->reg_illisible, "journal", e->journal ? json_incref((json_t *)e->journal) : json_array());
mauvais:
	json_decref(fichiers);
	json_decref(reglages);
	json_decref(diff);
	json_decref(appl);
	return v;
}
