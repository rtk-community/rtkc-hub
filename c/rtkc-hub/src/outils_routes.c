/* Outils des routes de l'étape 2, suite (outils_routes.h). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "json.h"
#include "log.h"
#include "outils_routes.h"

#include "mh_common.h"

void mh_f64s(double v, char out[40])
{
	if (isnan(v))
		snprintf(out, 40, "NaN");
	else if (isinf(v))
		snprintf(out, 40, v > 0 ? "Infinity" : "-Infinity");
	else
		snprintf(out, 40, "%.17g", v);
}

json_t *mh_json_cell(mh_ctx *c, PGresult *r)
{
	json_t *v = nullptr;
	if (!mh_db_ok(r))
		mh_db_error(c, r);
	else if (PQntuples(r) == 0 || PQgetisnull(r, 0, 0))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "valeur JSON absente", 0);
	else if (!(v = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0))))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	PQclear(r);
	return v;
}

void mh_json_reply(mh_ctx *c, PGresult *r)
{
	json_t *v = mh_json_cell(c, r);
	if (v)
		mh_resp_json(c, 200, v);
}

bool mh_staff(mh_ctx *c, const mh_user *u)
{
	if (u->role != MH_ROLE_OWNER)
		return true;
	mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	return false;
}

bool mh_require(mh_ctx *c, const mh_user *u, mh_role min)
{
	if (u->role >= min)
		return true;
	mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	return false;
}

bool mh_nul_500(mh_ctx *c, const char *s, size_t n)
{
	if (!s || !memchr(s, 0, n))
		return false;
	mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
	return true;
}

bool mh_utc3(const char *pg, char out[40])
{
	/* « 2026-11-20 08:01:02.123456+00 » (TimeZone=UTC, DateStyle ISO) */
	size_t n = strlen(pg);
	if (n < 22 || pg[4] != '-' || pg[7] != '-' || pg[10] != ' ' || pg[13] != ':' || pg[16] != ':')
		return false;
	for (size_t i = 0; i < 19; i++)
		if (i != 4 && i != 7 && i != 10 && i != 13 && i != 16 && (pg[i] < '0' || pg[i] > '9'))
			return false;
	char frac[4] = "000";
	size_t i = 19;
	if (pg[i] == '.') {
		i++;
		for (size_t k = 0; pg[i] >= '0' && pg[i] <= '9'; i++, k++)
			if (k < 3)
				frac[k] = pg[i];
	}
	if (strcmp(pg + i, "+00") != 0)
		return false;
	snprintf(out, 40, "%.10sT%.8s.%sZ", pg, pg + 11, frac);
	return true;
}

json_t *mh_utc3_cell(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return json_null();
	char t[40];
	return mh_utc3(PQgetvalue(r, row, col), t) ? json_string(t) : nullptr;
}

void mh_strip_control(const char *s, size_t n, size_t take, mh_buf *out)
{
	const unsigned char *u = (const unsigned char *)s;
	size_t kept = 0;
	for (size_t i = 0; i < n && (!take || kept < take);) {
		size_t w = u[i] < 0x80 ? 1 : u[i] < 0xE0 ? 2 : u[i] < 0xF0 ? 3 : 4;
		if (w > n - i)
			w = n - i;
		bool cc = u[i] < 0x20 || u[i] == 0x7F || (u[i] == 0xC2 && w == 2 && u[i + 1] <= 0x9F);
		if (!cc) {
			mh_buf_put(out, s + i, w);
			kept++;
		}
		i += w;
	}
}

bool mh_pg_ts_epoch_us(const char *pg, int64_t *us)
{
	char t[40];
	if (!mh_utc3(pg, t)) /* même forme lue ; microsecondes reprises du texte */
		return false;
	int64_t y = (pg[0] - '0') * 1000 + (pg[1] - '0') * 100 + (pg[2] - '0') * 10 + (pg[3] - '0');
	int64_t mo = (pg[5] - '0') * 10 + (pg[6] - '0'), d = (pg[8] - '0') * 10 + (pg[9] - '0');
	int64_t h = (pg[11] - '0') * 10 + (pg[12] - '0'), mi = (pg[14] - '0') * 10 + (pg[15] - '0');
	int64_t se = (pg[17] - '0') * 10 + (pg[18] - '0'), f = 0;
	size_t i = 19, k = 0;
	if (pg[i] == '.')
		for (i++; pg[i] >= '0' && pg[i] <= '9'; i++, k++)
			if (k < 6)
				f = f * 10 + (pg[i] - '0');
	for (; k < 6; k++)
		f *= 10;
	/* jours depuis 1970 (algorithme de H. Hinnant) */
	y -= mo <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
	int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	int64_t days = era * 146097 + doe - 719468;
	*us = ((days * 86400 + h * 3600 + mi * 60 + se) * 1000000) + f;
	return true;
}

void mh_station_unavailable(mh_ctx *c, PGresult *r)
{
	mh_error("API station : %s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	mh_station_error(c, 503, "unavailable", "service momentanément indisponible", 30);
}
