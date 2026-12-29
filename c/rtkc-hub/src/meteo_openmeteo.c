/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Module Open-Meteo du socle des sources météo (meteo_sources.h).
 *
 * Faits relevés sur les pages officielles le 16/12/2026 (lecture seule des pages, AUCUN appel aux
 * points d'accès de données) : réponse JSON avec « latitude », « longitude » (centre de la maille),
 * « elevation » (altitude d'un modèle de terrain de 90 m, qui sert à la mise à l'échelle), « utc_offset_seconds »,
 * « hourly » (tableau « time » en ISO 8601 SANS « Z » ni décalage, heure du fuseau demandé, GMT par
 * défaut, plus un tableau par variable). Variables : surface_pressure et pressure_msl (hPa),
 * temperature_2m (°C), relative_humidity_2m (%), dew_point_2m (°C) ; la vapeur d'eau intégrée
 * (total_column_integrated_water_vapour, kg/m2) n'existe que pour certains modèles (ECMWF, GFS 0,11°).
 * Erreur : HTTP 400 et {"error": true, "reason": "..."}. Pour ECMWF et Météo-France la pression de
 * surface est CALCULÉE à partir de la pression au niveau de la mer, de la température et de
 * l'altitude du terrain (pas une sortie native du modèle).
 *
 * VÉRIFIÉ LE 16/12/2026 PAR TROIS APPELS RÉELS (offre gratuite, sans clé, point générique ; voir
 * docs/conception/meteo-open-meteo-appels-reels.md) : forme « hourly », erreur 400, en-têtes
 * X-RateLimit-*, effet de « elevation » sur surface_pressure, aucune valeur « null » sur cet
 * échantillon. RESTENT NON VÉRIFIÉS : le bloc « current » (lu ici, mais seul « hourly » figure dans
 * l'exemple de la doc et dans les appels), les valeurs « null » en général, les réponses 429 et leur
 * comportement près de la limite, la vapeur d'eau de l'archive.
 *
 * Deux formes sont lues :
 *   - « current » : {"time": "2026-12-16T10:00", "surface_pressure": 1013.2, ...}
 *   - « hourly »  : {"time": [...], "surface_pressure": [...], ...} : on prend la dernière heure
 *     qui n'est pas dans le futur et qui porte au moins une grandeur lisible.
 *
 * L'adresse déjà remplie est celle du serveur Open-Meteo INCLUS dans le hub (MH_METEO_LOCAL_URL) ;
 * l'administrateur peut en mettre une autre (offre en ligne : pression de surface d'abord, puis
 * température et humidité ; au plus 10 variables et 2 semaines par appel, au-delà l'offre
 * compte plusieurs appels). Quand le serveur inclus n'atteint pas ses données, il répond 200 avec un
 * texte (« Unexpected error while streaming data », vu sur la version 1.9.0) : ce n'est pas un objet
 * JSON, la réponse est rejetée et compte comme une panne. L'analyse est stricte :
 *   - réponse qui n'est pas un objet JSON, doublon de clé, « error » vrai, date illisible ou dans
 *     le futur, grandeur de mauvais type, grandeur hors des bornes plausibles : REJETÉE en bloc,
 *     aucune valeur gardée ni corrigée ;
 *   - bloc absent ou sans aucune des trois grandeurs : PAS DE DONNÉE (jamais inventée) ;
 *   - une grandeur absente ou « null » : absente (la table garde NULL).
 * « elevation » (altitude du modèle de terrain), si elle est plausible, devient h_ref_m.
 * La sortie est celle d'un modèle : kind = « analyse », jamais « obs ».
 * Licence des données : CC BY 4.0, attribution « Weather data by Open-Meteo.com » avec lien. L'accès
 * GRATUIT est réservé à l'usage non commercial ; l'offre payante (hôte customer-api, clé « apikey »)
 * est le choix de chaque installation.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "meteo_sources.h"

#include "mh_common.h"

#define OM_MAX_REPONSE ((size_t)256 * 1024)

/* 0 : absente ou nulle ; 1 : lue ; -1 : de mauvais type ou non finie. */
static int nombre(const json_t *o, const char *k, double *v)
{
	const json_t *x = json_object_get(o, k);
	if (!x || json_is_null(x))
		return 0;
	if (!json_is_number(x))
		return -1;
	*v = json_number_value(x);
	return isfinite(*v) ? 1 : -1;
}

static const char *const OM_NOMS[] = {"surface_pressure", "temperature_2m", "relative_humidity_2m"};

/* Unités annoncées par la source (« hourly_units », « current_units ») : hPa, °C, %. Une adresse réglée à la main
 * peut en demander d'autres (temperature_unit=fahrenheit) : la valeur serait rangée fausse. Absentes : rien à dire. */
static bool unites_ok(const json_t *u)
{
	static const char *const unites[] = {"hPa", "°C", "%"};
	if (!u || json_is_null(u))
		return true;
	if (!json_is_object(u))
		return false;
	for (size_t k = 0; k < 3; k++) {
		const json_t *x = json_object_get(u, OM_NOMS[k]);
		if (x && (!json_is_string(x) || strcmp(json_string_value(x), unites[k]) != 0))
			return false;
	}
	return true;
}

static mh_meteo_an analyser(const char *corps, size_t n, int64_t maintenant, mh_meteo_obs *obs, char *err, size_t el)
{
#define RET(code, m)                                                                                                   \
	do {                                                                                                           \
		snprintf(err, el, "%s", m);                                                                            \
		json_decref(j);                                                                                        \
		json_decref(plat);                                                                                     \
		return code;                                                                                           \
	} while (0)
	*obs = (mh_meteo_obs){0};
	if (el)
		err[0] = 0;
	json_t *j = nullptr, *plat = nullptr; /* plat : « current » reconstitué depuis la dernière heure de « hourly » */
	if (!corps || n == 0 || n > OM_MAX_REPONSE)
		RET(MH_METEO_AN_REJETEE, "réponse vide ou trop grosse");
	json_error_t je;
	j = json_loadb(corps, n, JSON_REJECT_DUPLICATES, &je);
	if (!json_is_object(j))
		RET(MH_METEO_AN_REJETEE, "réponse illisible : objet JSON attendu");
	const json_t *er = json_object_get(j, "error");
	if (er && !json_is_false(er) && !json_is_null(er)) {
		/* {"error": true, "reason": "..."} : la raison n'est PAS reprise (elle peut citer l'adresse demandée, donc la clé) */
		RET(MH_METEO_AN_REJETEE, "la source signale une erreur");
	}
	if (!unites_ok(json_object_get(j, "hourly_units")) || !unites_ok(json_object_get(j, "current_units")))
		RET(MH_METEO_AN_REJETEE, "unités inattendues : hPa, °C et % exigés");
	const json_t *cur = json_object_get(j, "current");
	if (!cur || json_is_null(cur)) {
		const json_t *hr = json_object_get(j, "hourly");
		if (!hr || json_is_null(hr))
			RET(MH_METEO_AN_SANS_DONNEE, "ni bloc current ni bloc hourly");
		const json_t *tt = json_object_get(hr, "time");
		if (!json_is_object(hr) || !json_is_array(tt) || json_array_size(tt) == 0 || json_array_size(tt) > 400)
			RET(MH_METEO_AN_REJETEE, "bloc hourly illisible");
		double off0 = 0;
		if (nombre(j, "utc_offset_seconds", &off0) < 0 || off0 < -86400 || off0 > 86400)
			RET(MH_METEO_AN_REJETEE, "décalage horaire illisible");
		for (size_t i = json_array_size(tt); i-- > 0 && !plat;) {
			const json_t *ti = json_array_get(tt, i);
			int64_t v = 0;
			if (json_is_string(ti)) {
				if (!mh_meteo_temps_iso(json_string_value(ti), json_string_length(ti), &v))
					RET(MH_METEO_AN_REJETEE, "date illisible");
				v -= (int64_t)off0;
			} else if (json_is_integer(ti)) {
				v = (int64_t)json_integer_value(ti);
			} else {
				RET(MH_METEO_AN_REJETEE, "date illisible");
			}
			if (v > maintenant)
				continue; /* heure à venir, même de quelques minutes : une prévision, pas une valeur courante
					   * (la réponse réelle du 16/12/2026 à 13:57 portait déjà l'heure 14:00) */
			json_t *c = json_object();
			bool une = false;
			for (size_t k = 0; k < 3; k++) {
				const json_t *ar = json_object_get(hr, OM_NOMS[k]);
				if (!ar || json_is_null(ar))
					continue;
				if (!json_is_array(ar) || json_array_size(ar) != json_array_size(tt)) {
					json_decref(c);
					RET(MH_METEO_AN_REJETEE, "tableau de grandeur illisible");
				}
				const json_t *x = json_array_get(ar, i);
				if (json_is_null(x))
					continue;
				if (!json_is_number(x)) {
					json_decref(c);
					RET(MH_METEO_AN_REJETEE, "grandeur de mauvais type");
				}
				json_object_set(c, OM_NOMS[k], (json_t *)x);
				une = true;
			}
			if (!une) {
				json_decref(c);
				continue;
			}
			json_object_set_new(c, "time", json_integer((json_int_t)v));
			plat = c;
		}
		if (!plat)
			RET(MH_METEO_AN_SANS_DONNEE, "aucune heure passée avec une valeur");
		cur = plat;
	}
	if (!json_is_object(cur))
		RET(MH_METEO_AN_REJETEE, "bloc current illisible");
	double p = 0, t = 0, h = 0, e = 0, off = 0;
	int kp = nombre(cur, "surface_pressure", &p), kt = nombre(cur, "temperature_2m", &t),
	    kh = nombre(cur, "relative_humidity_2m", &h);
	if (kp < 0 || kt < 0 || kh < 0)
		RET(MH_METEO_AN_REJETEE, "grandeur de mauvais type");
	if (!kp && !kt && !kh)
		RET(MH_METEO_AN_SANS_DONNEE, "aucune grandeur");
	/* date : texte « AAAA-MM-JJTHH:MM » (heure du fuseau de la réponse) ou secondes Unix */
	const json_t *tm = json_object_get(cur, "time");
	int64_t tv = 0;
	if (json_is_string(tm)) {
		int ko = nombre(j, "utc_offset_seconds", &off);
		if (ko < 0 || (ko && (off < -86400 || off > 86400 || off != floor(off))))
			RET(MH_METEO_AN_REJETEE, "décalage horaire illisible");
		if (!mh_meteo_temps_iso(json_string_value(tm), json_string_length(tm), &tv))
			RET(MH_METEO_AN_REJETEE, "date illisible");
		tv -= (int64_t)off;
	} else if (json_is_integer(tm) && json_integer_value(tm) > 946684800 && json_integer_value(tm) < 4102444800) {
		tv = (int64_t)json_integer_value(tm);
	} else {
		RET(MH_METEO_AN_REJETEE, "date absente ou illisible");
	}
	if (tv > maintenant + 600)
		RET(MH_METEO_AN_REJETEE, "date dans le futur");
	*obs = (mh_meteo_obs){.t_valid = tv, .a_p = kp > 0, .a_t = kt > 0, .a_rh = kh > 0,
			      .p_hpa = kp > 0 ? p : 0, .t_c = kt > 0 ? t : 0, .rh_pct = kh > 0 ? h : 0,
			      .p_derivee = kp > 0}; /* appels réels du 16/12/2026 : surface_pressure suit elevation */
	if (nombre(j, "elevation", &e) > 0 && e >= -500 && e <= 9000) {
		obs->a_h = true;
		obs->h_ref_m = e;
	}
	if (!mh_meteo_bornes_ok(obs, err, el)) {
		*obs = (mh_meteo_obs){0};
		json_decref(j);
		json_decref(plat);
		return MH_METEO_AN_REJETEE;
	}
	json_decref(j);
	json_decref(plat);
	return MH_METEO_AN_OK;
#undef RET
}

/* ---- Dernière exécution du modèle, sur un serveur LOCAL (décision du 18/12/2026) ------------------------
 *
 * Le serveur Open-Meteo installé à côté du hub (docs/exploitation/meteo-serveur-local.md) sert, sans clé,
 * le fichier de métadonnées que leur dépôt de données publié documente : « Upon update, metadata is written
 * to data/<model>/static/meta.json » (README de github.com/open-meteo/open-data). Vu le 18/12/2026 sur le
 * serveur 1.9.0 : GET /data/<modèle>/static/meta.json → 200, avec (entre autres) les entiers
 * « last_run_initialisation_time », « last_run_availability_time » (secondes Unix UTC) et
 * « update_interval_seconds ». Seuls ces trois champs sont lus ; les autres sont ignorés.
 *
 * Adresse : même schéma et même hôte (et port) que le gabarit, le modèle étant le paramètre « models= »
 * du gabarit, UN seul nom [a-z0-9_]. Le service public (hôtes *.open-meteo.com) est refusé : ce réglage
 * est réservé au serveur local, aucun appel public n'en sort. */

#define OM_META_MAX ((size_t)64 * 1024)

static bool hote_public(const char *h, size_t n)
{
	static const char pub[] = "open-meteo.com";
	size_t p = sizeof pub - 1;
	if (n < p)
		return false;
	for (size_t i = 0; i < p; i++)
		if (tolower((unsigned char)h[n - p + i]) != pub[i])
			return false;
	return n == p || h[n - p - 1] == '.';
}

static bool exec_adresse(const char *g, char *url, size_t n, char *modele, size_t mn, char *err, size_t el)
{
#define REFUS(t)                                                                                                       \
	do {                                                                                                           \
		if (err && el)                                                                                         \
			snprintf(err, el, "%s", t);                                                                    \
		return false;                                                                                          \
	} while (0)
	size_t sch = !strncmp(g, "https://", 8) ? 8 : !strncmp(g, "http://", 7) ? 7 : 0;
	if (!sch)
		REFUS("lecture de l'exécution : adresse http ou https attendue");
	size_t fin = sch + strcspn(g + sch, "/?#");
	const char *hote = g + sch;
	size_t hl = fin - sch;
	bool hote_ok = hl > 0;
	for (size_t i = 0; i < hl && hote_ok; i++) /* nom, IPv4 ou [IPv6], port : rien d'autre (trouvé par le fuzz) */
		hote_ok = isalnum((unsigned char)hote[i]) || strchr(".-:[]", hote[i]) != nullptr;
	for (size_t i = 0; i + 1 < hl && hote_ok; i++)
		hote_ok = !(hote[i] == '.' && hote[i + 1] == '.');
	if (!hote_ok)
		REFUS("lecture de l'exécution : hôte de l'adresse illisible");
	size_t hn = hl;
	if (hote[0] != '[') { /* sans le port */
		const char *dp = memchr(hote, ':', hl);
		if (dp)
			hn = (size_t)(dp - hote);
	}
	if (hote_public(hote, hn))
		REFUS("lecture de l'exécution : serveur local seulement, pas le service public d'Open-Meteo");
	const char *q = strchr(g, '?');
	const char *mod = nullptr;
	size_t ml = 0;
	int vus = 0;
	for (const char *p = q ? q + 1 : nullptr; p && *p;) {
		size_t l = strcspn(p, "&#");
		if (l > 7 && !strncmp(p, "models=", 7)) {
			mod = p + 7;
			ml = l - 7;
			vus++;
		}
		p += l;
		if (*p != '&')
			break;
		p++;
	}
	if (vus != 1 || ml == 0 || ml > 64)
		REFUS("lecture de l'exécution : l'adresse doit donner un seul modèle (models=…)");
	for (size_t i = 0; i < ml; i++)
		if (!islower((unsigned char)mod[i]) && !isdigit((unsigned char)mod[i]) && mod[i] != '_')
			REFUS("lecture de l'exécution : un seul modèle, lettres minuscules, chiffres et _");
	int k = snprintf(url, n, "%.*s/data/%.*s/static/meta.json", (int)fin, g, (int)ml, mod);
	if (k < 0 || (size_t)k >= n || (size_t)snprintf(modele, mn, "%.*s", (int)ml, mod) >= mn)
		REFUS("lecture de l'exécution : adresse trop longue");
	return true;
#undef REFUS
}

static bool entier(const json_t *o, const char *k, int64_t lo, int64_t hi, int64_t *v)
{
	const json_t *x = json_object_get(o, k);
	if (!json_is_integer(x) || json_integer_value(x) < lo || json_integer_value(x) > hi)
		return false;
	*v = json_integer_value(x);
	return true;
}

static bool exec_analyser(const char *corps, size_t n, int64_t maintenant, mh_meteo_execution *x, char *err, size_t el)
{
	*x = (mh_meteo_execution){0};
	if (err && el)
		err[0] = 0;
	json_t *j = n <= OM_META_MAX ? json_loadb(corps, n, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
	mh_meteo_execution v = {0};
	bool ok = json_is_object(j) && entier(j, "last_run_initialisation_time", 946684800, maintenant + 86400, &v.init) &&
		  entier(j, "last_run_availability_time", v.init, maintenant + 3600, &v.dispo);
	if (ok && json_object_get(j, "update_interval_seconds"))
		ok = entier(j, "update_interval_seconds", 60, 86400 * 31, &v.intervalle);
	json_decref(j);
	if (!ok) {
		if (err && el)
			snprintf(err, el, "exécution du modèle illisible ou hors bornes");
		return false;
	}
	*x = v;
	return true;
}

const mh_meteo_module mh_meteo_mod_openmeteo = {
	.id = "open-meteo",
	.nom = "Open-Meteo",
	.licence = "Weather data by Open-Meteo.com (https://open-meteo.com/), licence CC BY 4.0 ; accès gratuit réservé "
		   "à l'usage non commercial",
	.kind = "analyse",
	.aide_adresse = "https://<hôte>/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,"
			"temperature_2m,relative_humidity_2m&past_hours=3&forecast_hours=1 (exemple d'aide ; la forme de la "
			"réponse est vérifiée, ces paramètres précis ne sont pas essayés ; hôte gratuit api.open-meteo.com, non commercial ; hôte payant "
			"customer-api.open-meteo.com avec clé « apikey » ; d'origine : le serveur inclus dans le hub, sans "
			"adresse à donner)",
	.limites_publiees = "offre gratuite publiée : 600 appels par minute, 5000 par heure, 10000 par jour (un appel de plus de "
			    "10 variables ou de plus de 2 semaines en compte plusieurs) ; en-têtes X-RateLimit-* confirmés le "
			    "16/12/2026. Nos valeurs par défaut restent bien plus basses.",
	.verification = "Vérifié le 16/12/2026 par 3 appels réels : forme « hourly » (heures ISO sans Z, une valeur par "
			"heure), erreur 400 (corps {\"error\":true,\"reason\":…}), en-têtes X-RateLimit-* (coût, limite, "
			"reste, remise à zéro), altitude « elevation » (altitude du modèle de terrain), aucune valeur nulle "
			"sur cet échantillon. La pression de surface est DÉRIVÉE par la source (pression au niveau de la mer, "
			"température et altitude) : elle est signalée comme telle. Non vérifié : réponse 429, heures "
			"interrompues, vapeur d'eau intégrée, modèle best_match, prix, comportement près de la limite.",
	.max_reponse = OM_MAX_REPONSE,
	.analyser = analyser,
	.exec_adresse = exec_adresse,
	.exec_analyser = exec_analyser,
	.exec_max_reponse = OM_META_MAX,
};
