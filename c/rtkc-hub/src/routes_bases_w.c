/*
 * Étape 2 : écritures des bases et des bancs (api/bases.rs : create, update, bulk, archive,
 * set_state, regenerate_credentials, create_bench) et leurs suites vers le caster
 * (castercfg::sync : fichiers réécrits et rechargement ; caster_followup : coupure de la source
 * d'une base mise en quarantaine ou archivée, en arrière-plan comme le Rust).
 *
 * Le SQL est celui du Rust, mot pour mot. Les valeurs passent en texte ; un texte qui contient un
 * octet nul est refusé par PostgreSQL quand sqlx l'envoie (erreur interne) : le C le refuse au
 * même endroit, avant d'envoyer la requête (libpq couperait le texte au premier zéro).
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_journal.h"
#include "castercfg.h"
#include "noms_montages.h"
#include "bases_lieux.h"
#include "comptes.h"
#include "fond.h"
#include "json.h"
#include "log.h"
#include "mapi.h"
#include "near.h"
#include "outils_routes.h"
#include "repere_reference.h"
#include "routes.h"
#include "bases_validation.h"
#include "bases_absentes.h"
#include "routes_bases_regles.h"
#include "gnss_codec/gc_geo.h"
#include "routes_bases.h"
#include "routes_near.h"
#include "routes_meteo_commun.h"
#include "sql_bases.h"
#include "text.h"

#include "mh_common.h"

static const char *const STATES[5] = {"validation", "active", "degraded", "quarantine", "archived"};

static bool nul(const char *s, size_t n)
{
	return s && memchr(s, 0, n) != nullptr;
}

static bool eqn(const char *s, size_t n, const char *lit)
{
	return strlen(lit) == n && !memcmp(s, lit, n);
}

static bool known_state(const char *s, size_t n)
{
	for (size_t i = 0; i < 5; i++)
		if (eqn(s, n, STATES[i]))
			return true;
	return false;
}

static void internal_nul(mh_ctx *c)
{
	mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
}

static void f64s(double d, char out[40])
{
	snprintf(out, 40, "%.17g", d);
}

static const char *bools(bool b)
{
	return b ? "true" : "false";
}

/* Champ texte facultatif : valeur ou nullptr (NULL SQL). */
static const char *opt(const mh_field *f)
{
	return f->present ? f->s : nullptr;
}

/* Fiche d'une base (propre au hub C) : textes courts et position en bornes, comme à l'inscription
 * publique. Vrai, ou 400 rendu. L'octet nul garde son refus à lui. */
static bool fiche_ok(mh_ctx *c, const mh_field *const textes[3], const mh_field *lat, const mh_field *lon)
{
	for (size_t k = 0; k < 3; k++)
		if (textes[k]->present && !nul(textes[k]->s, textes[k]->len) && !mh_bases_texte_court(textes[k], 100)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "identifiant, pays ou réseau : 100 caractères au plus, sans caractère de contrôle", 0);
			return false;
		}
	if ((lat->present && !(lat->d >= -90.0 && lat->d <= 90.0)) || (lon->present && !(lon->d >= -180.0 && lon->d <= 180.0))) {
		mh_api_error(c, MH_E_BAD_REQUEST, "position_invalid", "position : latitude de -90 à 90, longitude de -180 à 180", 0);
		return false;
	}
	return true;
}

/* ------------------------------------------------------------------ POST /api/v1/bases */

enum {
	C_MP, C_ORIGIN, C_ID, C_COUNTRY, C_NET, C_LAT, C_LON, C_OWNER, C_BENCH, C_QC, C_STATE,
	C_RHOST, C_RPORT, C_RUSER, C_RPW, C_RX, C_RY, C_RZ, C_N
};

void mh_h_bases_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[C_N] = {
		{.name = "mountpoint", .type = MH_T_STR},     {.name = "origin", .type = MH_T_OPT_STR},
		{.name = "identifier", .type = MH_T_OPT_STR}, {.name = "country", .type = MH_T_OPT_STR},
		{.name = "network", .type = MH_T_OPT_STR},    {.name = "lat", .type = MH_T_OPT_F64},
		{.name = "lon", .type = MH_T_OPT_F64},	      {.name = "owner_id", .type = MH_T_OPT_I64},
		{.name = "bench", .type = MH_T_OPT_STR},      {.name = "qc_enabled", .type = MH_T_OPT_BOOL},
		{.name = "state", .type = MH_T_OPT_STR},      {.name = "remote_host", .type = MH_T_OPT_STR},
		{.name = "remote_port", .type = MH_T_OPT_I32}, {.name = "remote_user", .type = MH_T_OPT_STR},
		{.name = "remote_password", .type = MH_T_OPT_STR}, {.name = "ref_x", .type = MH_T_OPT_F64},
		{.name = "ref_y", .type = MH_T_OPT_F64},      {.name = "ref_z", .type = MH_T_OPT_F64}};
	char pw[17] = "";
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewBase", f, C_N) != 0)
		goto done;
	if (u.role < MH_ROLE_OPERATOR) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto fields;
	}
	const char *mp = f[C_MP].s;
	size_t mpl = f[C_MP].len;
	if (!mh_valid_mountpoint(mp, mpl)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "mountpoint invalide (lettres, chiffres, _ - . ; 100 car. max)", 0);
		goto fields;
	}
	const char *origin = f[C_ORIGIN].present ? f[C_ORIGIN].s : "local";
	size_t ol = f[C_ORIGIN].present ? f[C_ORIGIN].len : 5;
	bool local = eqn(origin, ol, "local");
	if (!local && !eqn(origin, ol, "remote")) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "origin : local ou remote (les bases proxy sont synchronisées automatiquement)", 0);
		goto fields;
	}
	if (!local && !f[C_RHOST].present) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "remote_host requis pour une base remote", 0);
		goto fields;
	}
	const char *state = f[C_STATE].present ? f[C_STATE].s : "active";
	if (!known_state(state, f[C_STATE].present ? f[C_STATE].len : 6)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "état inconnu", 0);
		goto fields;
	}
	enum mh_nom pris = mh_nom_montage(db, &c->app->cfg, mp, false, false, false);
	if (pris != MH_NOM_LIBRE) {
		if (pris == MH_NOM_ERREUR)
			mh_api_error(c, MH_E_INTERNAL, nullptr, "vérification du nom impossible", 0);
		else
			mh_api_error(c, MH_E_CONFLICT, nullptr, pris == MH_NOM_BASE ? "ce mountpoint est déjà pris : celui d'une base" :
				     pris == MH_NOM_FLUX ? "ce mountpoint est déjà pris : celui d'un flux du hub (sortie SSR, éphémérides ou Ginan)" :
				     "ce mountpoint est déjà pris", 0);
		goto fields;
	}
	if (local && mh_random_token(pw, 16) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto fields;
	}
	static const int texts[] = {C_ID, C_COUNTRY, C_NET, C_BENCH, C_RHOST, C_RUSER, C_RPW};
	for (size_t k = 0; k < sizeof texts / sizeof texts[0]; k++)
		if (f[texts[k]].present && nul(f[texts[k]].s, f[texts[k]].len)) {
			internal_nul(c);
			goto fields;
		}
	if (!fiche_ok(c, (const mh_field *const[]){&f[C_ID], &f[C_COUNTRY], &f[C_NET]}, &f[C_LAT], &f[C_LON]))
		goto fields;
	char owner[32], lat[40], lon[40], port[32], rx[40], ry[40], rz[40];
	if (f[C_OWNER].present)
		mh_i64s(f[C_OWNER].i, owner);
	if (f[C_LAT].present)
		f64s(f[C_LAT].d, lat);
	if (f[C_LON].present)
		f64s(f[C_LON].d, lon);
	mh_i64s(f[C_RPORT].present ? f[C_RPORT].i : 2101, port);
	if (f[C_RX].present)
		f64s(f[C_RX].d, rx);
	if (f[C_RY].present)
		f64s(f[C_RY].d, ry);
	if (f[C_RZ].present)
		f64s(f[C_RZ].d, rz);
	bool have_ref = f[C_RX].present && f[C_RY].present && f[C_RZ].present;
	char pays[4] = "";
	if (!f[C_COUNTRY].present && f[C_LAT].present && f[C_LON].present)
		mh_lieux_pays(f[C_LAT].d, f[C_LON].d, pays);
	const char *v[21] = {mp,
			     local ? "local" : "remote",
			     state,
			     f[C_OWNER].present ? owner : nullptr,
			     f[C_ID].present ? f[C_ID].s : mp,
			     f[C_COUNTRY].present ? f[C_COUNTRY].s : pays,
			     f[C_NET].present ? f[C_NET].s : "",
			     f[C_LAT].present ? lat : nullptr,
			     f[C_LON].present ? lon : nullptr,
			     opt(&f[C_BENCH]),
			     f[C_QC].present ? bools(f[C_QC].b) : "true",
			     local ? mp : nullptr,
			     local ? pw : nullptr,
			     opt(&f[C_RHOST]),
			     port,
			     opt(&f[C_RUSER]),
			     opt(&f[C_RPW]),
			     f[C_RX].present ? rx : nullptr,
			     f[C_RY].present ? ry : nullptr,
			     f[C_RZ].present ? rz : nullptr,
			     have_ref ? "declared" : nullptr};
	PGresult *r = mh_q(db,
			   "INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, country, network, lat, lon, bench, qc_enabled,\n"
			   "                            source_user, source_password, remote_host, remote_port, remote_user, remote_password,\n"
			   "                            ref_x, ref_y, ref_z, ref_source)\n"
			   "         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21)",
			   21, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	PQclear(r);
	char err[512];
	int sync = mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	bool reloaded = mh_caster_repris(sync, "sourcetable") && mh_caster_repris(sync, "source.auth");
	json_t *b;
	if (mh_bases_load(c, db, mp, mpl, &b) != 0)
		goto fields;
	json_t *cred = local ? json_pack("{s:s%, s:s%, s:s, s:s}", "mountpoint", mp, mpl, "user", mp, mpl,
					 "password", pw, "note",
					 "affiché une seule fois ; RTKBase : mot de passe NTRIP du mountpoint")
			     : json_null();
	if (!cred || json_object_set_new(b, "source_credentials", cred) != 0 ||
	    json_object_set_new(b, "caster_reloaded", json_boolean(reloaded)) != 0) {
		json_decref(b);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	mh_resp_json(c, 200, b);
fields:
	mh_fields_free(f, C_N);
done:
	mh_wipe(pw, sizeof pw);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ PATCH /api/v1/bases/{mp} */

enum {
	U_ID, U_COUNTRY, U_NET, U_LAT, U_LON, U_QC, U_BENCH, U_OWNER, U_RX, U_RY, U_RZ, U_RHOST,
	U_RPORT, U_RUSER, U_RPW, U_VPN, U_VBS, U_PPP, U_GINAN, U_RTK, U_RTKREF, U_RESET, U_FRAME,
	U_POINT, U_ANT, U_ARP, U_DECID, U_DEC, U_NEAR, U_NEAR_MOTIF, U_EPOQUE, U_VX, U_VY,
	U_VZ, U_N
};

/* Texte lié avec un octet nul : PostgreSQL le refuse quand sqlx l'envoie (erreur interne) ;
 * le C s'arrête au même endroit sans envoyer la requête. ROLLBACK, 500, -1. */
static int nul_fail(mh_ctx *c, mh_db *db)
{
	mh_db_rollback(db);
	internal_nul(c);
	return -1;
}

/* Étape d'une transaction (set! du Rust) : la requête Q n'est envoyée que si `bad` est faux. */
#define STEP(bad, Q) ((bad) ? nul_fail(c, db) : mh_tx_step(c, db, (Q)))

/* RefFrame::parse(f).name() ; nullptr si inconnu. */
static const char *ref_frame(const char *s, size_t n)
{
	char k[64];
	size_t m = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		bool alnum = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
		if (!alnum)
			continue;
		if (m + 1 >= sizeof k)
			return nullptr;
		k[m++] = (char)(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
	}
	k[m] = '\0';
	static const char *const itrf[] = {"ITRF2020", "IGS20", "ITRF", "WGS84"};
	static const char *const etrf[] = {"ETRF2000", "ETRS89", "RGF93", "RGF93V2", "RGF93V2B"};
	for (size_t i = 0; i < 4; i++)
		if (!strcmp(k, itrf[i]))
			return "ITRF2020";
	for (size_t i = 0; i < 5; i++)
		if (!strcmp(k, etrf[i]))
			return "ETRF2000";
	return nullptr;
}

/* ppp::RefPoint::parse(p).name() : p.trim().to_ascii_lowercase() ; nullptr si inconnu. */
static const char *ref_point(const char *s, size_t n)
{
	size_t a, l;
	mh_trim_unicode(s, n, &a, &l);
	char k[16];
	if (l >= sizeof k)
		return nullptr;
	for (size_t i = 0; i < l; i++) {
		char ch = s[a + i];
		k[i] = (char)(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
	}
	k[l] = '\0';
	if (!strcmp(k, "arp"))
		return "arp";
	if (!strcmp(k, "apc_l1") || !strcmp(k, "l1_pc"))
		return "apc_l1";
	if (!strcmp(k, "marker"))
		return "marker";
	return nullptr;
}

/* Longueur du caractère UTF-8 en s[i] (texte valide) et son point de code. */
static size_t utf8_at(const char *s, size_t n, size_t i, uint32_t *cp)
{
	unsigned char ch = (unsigned char)s[i];
	size_t k = ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
	if (i + k > n)
		k = n - i;
	uint32_t v = k == 1 ? ch : k == 2 ? (ch & 0x1fu) : k == 3 ? (ch & 0x0fu) : (ch & 0x07u);
	for (size_t j = 1; j < k; j++)
		v = (v << 6) | ((unsigned char)s[i + j] & 0x3fu);
	*cp = v;
	return k;
}

/* split_whitespace().collect::<Vec<_>>().join(" ") */
static void join_words(const char *s, size_t n, mh_buf *out)
{
	bool word = false, any = false;
	for (size_t i = 0; i < n;) {
		uint32_t cp;
		size_t k = utf8_at(s, n, i, &cp);
		if (mh_uni_space(cp)) {
			word = false;
		} else {
			if (!word && any)
				mh_buf_putc(out, ' ');
			mh_buf_put(out, s + i, k);
			word = any = true;
		}
		i += k;
	}
}

/* decipede::hardware_id : trim + to_ascii_lowercase, 16 hexadécimaux ; faux sinon. */
static bool hardware_id(const char *s, size_t n, char out[17])
{
	size_t a, l;
	mh_trim_unicode(s, n, &a, &l);
	if (l != 16)
		return false;
	for (size_t i = 0; i < 16; i++) {
		char ch = s[a + i];
		if (ch >= 'A' && ch <= 'F')
			ch = (char)(ch + 32);
		if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
			return false;
		out[i] = ch;
	}
	out[16] = '\0';
	return true;
}

/* Année décimale de maintenant, règle de ge_decimal_year. */
static double annee_decimale(void)
{
	return 2000.0 + ((double)time(nullptr) / 86400.0 - 10957.5) / 365.25;
}

#define SET(COL, val, bad)                                                                             \
	do {                                                                                           \
		const char *pv_[2] = {mp, (val)};                                                      \
		if (STEP(mpnul || (bad),                                                                \
			 mh_q(db, "UPDATE bases SET " COL " = $2, updated_at = now() WHERE mountpoint = $1", 2, \
			      pv_, nullptr)) != 0)                                                     \
			goto fields;                                                                   \
	} while (0)

#define SET_STR(COL, F)                                                                                \
	do {                                                                                           \
		if (f[F].present)                                                                      \
			SET(COL, f[F].s, nul(f[F].s, f[F].len));                                       \
	} while (0)

#define SET_BOOL(COL, F)                                                                               \
	do {                                                                                           \
		if (f[F].present)                                                                      \
			SET(COL, bools(f[F].b), false);                                                \
	} while (0)

#define SET_F64(COL, F)                                                                                \
	do {                                                                                           \
		if (f[F].present) {                                                                    \
			char t_[40];                                                                   \
			f64s(f[F].d, t_);                                                              \
			SET(COL, t_, false);                                                           \
		}                                                                                      \
	} while (0)

/* Rejet après validation dans la transaction : ROLLBACK puis 400. */
#define BAD(msg)                                                                                       \
	do {                                                                                           \
		mh_db_rollback(db);                                                                    \
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, (msg), 0);                                  \
		goto fields;                                                                           \
	} while (0)

/* `owner_id` demandé dans la modification : s'il change vraiment, l'accord météo donné par l'ancien propriétaire est
 * effacé avec les valeurs de sa case (routes_meteo_commun.h). Ligne verrouillée jusqu'à la fin de la transaction.
 * 0, ou -1 (transaction annulée, réponse écrite). */
static int proprietaire_change(mh_ctx *c, mh_db *db, const char *mp, int64_t nouveau, int64_t acteur)
{
	char t[32];
	mh_i64s(nouveau, t);
	const char *v[2] = {mp, nouveau != 0 ? t : nullptr};
	if (!mh_meteo_accords_verrouiller(db)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return -1;
	}
	PGresult *r = mh_q(db, "SELECT owner_id IS DISTINCT FROM $2::bigint FROM bases WHERE mountpoint = $1 FOR UPDATE", 2, v, nullptr);
	bool change = mh_db_ok(r) && PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	if (mh_tx_step(c, db, r) != 0)
		return -1;
	if (!change || mh_meteo_accord_oublier(db, mp, acteur))
		return 0;
	mh_db_rollback(db);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	return -1;
}

/* Position donnée par un simple propriétaire (PROPRE AU HUB C, docs/hub-c/near-bases.md, § 1) : la table des
 * sources la publie et NEAR s'en sert, elle ne peut donc pas s'écarter de celle que la base envoie. Jugée sur
 * les deux coordonnées ensemble, base verrouillée. La même position renvoyée passe toujours : elle a pu être
 * fixée par l'équipe. 0, ou -1 (transaction annulée, réponse écrite). */
static int position_proprietaire(mh_ctx *c, mh_db *db, const char *mp, const mh_field *la, const mh_field *lo, int64_t compte)
{
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT lat, lon FROM bases WHERE mountpoint = $1 FOR UPDATE", 1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		mh_db_rollback(db);
		return -1;
	}
	double p[2];
	bool change = false, seule = false;
	const mh_field *f[2] = {la, lo};
	for (int i = 0; i < 2; i++) {
		bool vide = PQgetisnull(r, 0, i);
		double avant = vide ? 0.0 : strtod(PQgetvalue(r, 0, i), nullptr);
		p[i] = f[i]->present ? f[i]->d : avant;
		seule = seule || (vide && !f[i]->present);
		change = change || (f[i]->present && (vide || f[i]->d < avant || f[i]->d > avant));
	}
	PQclear(r);
	if (!change)
		return 0;
	if (seule || !(fabs(p[0]) <= 90.0 && fabs(p[1]) <= 180.0)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, seule ? "position_incomplete" : "position_invalid",
			     seule ? "latitude et longitude vont ensemble : donnez les deux"
				   : "position hors du globe : latitude de -90 à 90 degrés, longitude de -180 à 180",
			     0);
		return -1;
	}
	double m = 0.0;
	int k = mh_near_ecart_1005(db, mp, p[0], p[1], &m);
	if (k > 0 && !(m <= MH_NEAR_PROPRIETAIRE_M)) {
		char msg[320];
		snprintf(msg, sizeof msg,
			 "position à %.0f %s de celle que la base envoie (message RTCM 1005 ou 1006), pour 500 m au plus. "
			 "Vérifiez la latitude et la longitude, ou réglez la position dans la Station ; un opérateur du hub peut "
			 "enregistrer une autre position",
			 m < 10000.0 ? m : m / 1000.0, m < 10000.0 ? "m" : "km");
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, "position_far", msg, 0);
		return -1;
	}
	char acteur[32];
	mh_i64s(compte, acteur);
	/* Aucune 1005 encore reçue (base neuve) : gardée, mais NEAR attend que quelque chose la confirme. */
	if (k >= 0)
		k = k > 0 ? mh_near_confirmee(db, mp, MH_NEAR_A_CONFIRMER, acteur) : mh_near_attendre(db, mp, MH_NEAR_A_CONFIRMER, acteur);
	if (k >= 0)
		return 0;
	mh_db_rollback(db);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	return -1;
}

/* Base inconnue : 404 avant de parler de NEAR. */
static int near_existe(mh_ctx *c, mh_db *db, const char *mp)
{
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	int rc = mh_db_ok(r) && PQntuples(r) == 1 ? 0 : -1;
	if (rc != 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		mh_db_rollback(db);
	}
	PQclear(r);
	return rc;
}

void mh_h_bases_update(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[U_N] = {
		{.name = "identifier", .type = MH_T_OPT_STR},  {.name = "country", .type = MH_T_OPT_STR},
		{.name = "network", .type = MH_T_OPT_STR},     {.name = "lat", .type = MH_T_OPT_F64},
		{.name = "lon", .type = MH_T_OPT_F64},	       {.name = "qc_enabled", .type = MH_T_OPT_BOOL},
		{.name = "bench", .type = MH_T_OPT_STR},       {.name = "owner_id", .type = MH_T_OPT_I64},
		{.name = "ref_x", .type = MH_T_OPT_F64},       {.name = "ref_y", .type = MH_T_OPT_F64},
		{.name = "ref_z", .type = MH_T_OPT_F64},       {.name = "remote_host", .type = MH_T_OPT_STR},
		{.name = "remote_port", .type = MH_T_OPT_I32}, {.name = "remote_user", .type = MH_T_OPT_STR},
		{.name = "remote_password", .type = MH_T_OPT_STR}, {.name = "vpn_required", .type = MH_T_OPT_BOOL},
		{.name = "vbs_excluded", .type = MH_T_OPT_BOOL}, {.name = "ppp_enabled", .type = MH_T_OPT_BOOL},
		{.name = "ginan_enabled", .type = MH_T_OPT_BOOL}, {.name = "rtk_enabled", .type = MH_T_OPT_BOOL},
		{.name = "rtk_reference", .type = MH_T_OPT_STR}, {.name = "reset_reference", .type = MH_T_OPT_BOOL},
		{.name = "ref_frame", .type = MH_T_OPT_STR},   {.name = "ref_point", .type = MH_T_OPT_STR},
		{.name = "antenna_real", .type = MH_T_OPT_STR}, {.name = "arp_height_m", .type = MH_T_OPT_F64},
		{.name = "decipede_id", .type = MH_T_OPT_STR}, {.name = "decipede", .type = MH_T_OPT_VALUE},
		{.name = "near_excluded", .type = MH_T_OPT_BOOL, .c_seul = true},
		{.name = "near_reason", .type = MH_T_OPT_STR, .c_seul = true},
		{.name = "ref_epoch", .type = MH_T_OPT_F64, .c_seul = true},
		{.name = "ref_vx", .type = MH_T_OPT_F64, .c_seul = true},
		{.name = "ref_vy", .type = MH_T_OPT_F64, .c_seul = true},
		{.name = "ref_vz", .type = MH_T_OPT_F64, .c_seul = true}};
	mh_near_demande near = {0};
	json_t *near_changees = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	if (mh_body(c, "UpdateBase", f, U_N) != 0)
		goto done;
	if (mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto fields;
	bool mpnul = nul(mp, mpl);
	bool operator = u.role >= MH_ROLE_OPERATOR;
	/* NEAR (propre au hub C, routes_near.h) : le propriétaire le voit, l'équipe le règle. */
	if ((f[U_NEAR].present || f[U_NEAR_MOTIF].present) && !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	if (mh_near_demande_lire(c, &f[U_NEAR], &f[U_NEAR_MOTIF], &near) != 0)
		goto fields;
	if (!fiche_ok(c, (const mh_field *const[]){&f[U_ID], &f[U_COUNTRY], &f[U_NET]}, &f[U_LAT], &f[U_LON]))
		goto fields;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto fields;
	}
	if (operator && f[U_OWNER].present && !mpnul && proprietaire_change(c, db, mp, f[U_OWNER].i, u.id) != 0)
		goto fields;
	bool place = f[U_LAT].present || f[U_LON].present;
	if (place && !operator && !mpnul && position_proprietaire(c, db, mp, &f[U_LAT], &f[U_LON], u.id) != 0)
		goto fields;
	SET_STR("identifier", U_ID);
	SET_STR("country", U_COUNTRY);
	SET_STR("network", U_NET);
	SET_F64("lat", U_LAT);
	SET_F64("lon", U_LON);
	if (operator) {
		/* Position donnée par l'équipe : plus rien à confirmer ni à contrôler. */
		if (place && !mpnul) {
			char t[32];
			mh_i64s(u.id, t);
			if (mh_near_confirmee(db, mp, MH_NEAR_A_CONFIRMER, t) < 0 ||
			    mh_near_confirmee(db, mp, MH_NEAR_A_CONTROLER, t) < 0) {
				mh_db_rollback(db);
				mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
				goto fields;
			}
		}
		SET_BOOL("qc_enabled", U_QC);
		if (f[U_BENCH].present)
			SET("bench", f[U_BENCH].len ? f[U_BENCH].s : nullptr, nul(f[U_BENCH].s, f[U_BENCH].len));
		if (f[U_OWNER].present) {
			char t[32];
			mh_i64s(f[U_OWNER].i, t);
			SET("owner_id", f[U_OWNER].i != 0 ? t : nullptr, false);
		}
		SET_STR("remote_host", U_RHOST);
		if (f[U_RPORT].present) {
			char t[32];
			mh_i64s(f[U_RPORT].i, t);
			SET("remote_port", t, false);
		}
		SET_STR("remote_user", U_RUSER);
		SET_STR("remote_password", U_RPW);
		SET_BOOL("vpn_required", U_VPN);
		SET_BOOL("vbs_excluded", U_VBS);
		SET_BOOL("ppp_enabled", U_PPP);
		SET_BOOL("ginan_enabled", U_GINAN);
		SET_BOOL("rtk_enabled", U_RTK);
		if (f[U_DECID].present) {
			size_t a, l;
			mh_trim_unicode(f[U_DECID].s, f[U_DECID].len, &a, &l);
			char hw[17];
			if (l != 0 && !hardware_id(f[U_DECID].s, f[U_DECID].len, hw))
				BAD("decipede_id : 16 caractères hexadécimaux");
			const char *pv[2] = {mp, l ? hw : nullptr};
			if (mpnul) {
				mh_db_rollback(db);
				mh_api_error(c, MH_E_CONFLICT, nullptr,
					     "cet identifiant Decipede est déjà associé à une autre base", 0);
				goto fields;
			}
			PGresult *r = mh_q(db,
					   "UPDATE bases SET decipede_id = $2, updated_at = now() WHERE mountpoint = $1",
					   2, pv, nullptr);
			bool ok = mh_db_ok(r);
			PQclear(r);
			if (!ok) {
				mh_db_rollback(db);
				mh_api_error(c, MH_E_CONFLICT, nullptr,
					     "cet identifiant Decipede est déjà associé à une autre base", 0);
				goto fields;
			}
		}
		if (f[U_DEC].present) {
			if (!json_is_object(f[U_DEC].j))
				BAD("decipede : objet attendu");
			mh_buf j;
			mh_buf_init(&j, 0);
			if (mh_json_dump(f[U_DEC].j, &j) != 0) {
				mh_buf_free(&j);
				mh_db_rollback(db);
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
				goto fields;
			}
			const char *pv[2] = {mp, j.data};
			int rc = STEP(mpnul,
				      mh_q(db, "UPDATE bases SET decipede = $2, updated_at = now() WHERE mountpoint = $1", 2,
					   pv, nullptr));
			mh_buf_free(&j);
			if (rc != 0)
				goto fields;
		}
		if (f[U_FRAME].present) {
			size_t a, l;
			mh_trim_unicode(f[U_FRAME].s, f[U_FRAME].len, &a, &l);
			const char *name = nullptr;
			if (l && !(name = ref_frame(f[U_FRAME].s + a, l)))
				BAD("repère inconnu : ETRF2000 (RGF93 v2b, ETRS89) ou ITRF2020");
			SET("ref_frame", name, false);
		}
		if (f[U_POINT].present) {
			size_t a, l;
			mh_trim_unicode(f[U_POINT].s, f[U_POINT].len, &a, &l);
			const char *name = nullptr;
			if (l && !(name = ref_point(f[U_POINT].s + a, l)))
				BAD("point de référence : arp, apc_l1 (centre de phase L1) ou marker");
			/* Propre au hub C : des coordonnées au repère au sol ne deviennent pas celles de l'antenne
			 * en changeant seulement l'étiquette (point_reference.h). */
			if ((!name || strcmp(name, "marker") != 0) && !mpnul && !(f[U_RESET].present && f[U_RESET].b) &&
			    !(f[U_RX].present && f[U_RY].present && f[U_RZ].present)) {
				const char *pv[1] = {mp};
				PGresult *r = mh_q(db,
						   "SELECT 1 FROM bases WHERE mountpoint = $1 AND ref_point = 'marker' AND ref_x IS NOT NULL",
						   1, pv, nullptr);
				if (!mh_db_ok(r)) {
					mh_db_error(c, r);
					PQclear(r);
					mh_db_rollback(db);
					goto fields;
				}
				bool au_sol = PQntuples(r) > 0;
				PQclear(r);
				if (au_sol)
					BAD("coordonnées enregistrées au repère au sol : donner ref_x, ref_y et ref_z du nouveau "
					    "point dans la même demande, ou adopter l'ARP d'un levé");
			}
			SET("ref_point", name, false);
		}
		if (f[U_ANT].present) {
			mh_buf a;
			mh_buf_init(&a, 0);
			join_words(f[U_ANT].s, f[U_ANT].len, &a);
			if (mh_buf_failed(&a) || a.len > 40) {
				mh_buf_free(&a);
				BAD("nom d'antenne trop long (ANTEX : 20 caractères)");
			}
			const char *pv[2] = {mp, a.len ? a.data : nullptr};
			int rc = STEP(mpnul || nul(a.data, a.len),
				      mh_q(db, "UPDATE bases SET antenna_real = $2, updated_at = now() WHERE mountpoint = $1",
					   2, pv, nullptr));
			mh_buf_free(&a);
			if (rc != 0)
				goto fields;
		}
		if (f[U_ARP].present) {
			double h = f[U_ARP].d;
			if (!(h < 0.0 || h <= 100.0))
				BAD("hauteur d'ARP hors domaine (0 à 100 m)");
			char t[40];
			f64s(h, t);
			SET("arp_height_m", h >= 0.0 ? t : nullptr, false);
		}
		if (f[U_RTKREF].present) {
			size_t a, l;
			mh_trim_unicode(f[U_RTKREF].s, f[U_RTKREF].len, &a, &l);
			const char *rr = f[U_RTKREF].s + a;
			if (l == mpl && !memcmp(rr, mp, mpl))
				BAD("une base ne peut pas être sa propre référence RTK");
			char *ref = strndup(rr, l);
			if (!ref) {
				mh_db_rollback(db);
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
				goto fields;
			}
			if (l) {
				if (nul(rr, l)) {
					free(ref);
					mh_db_rollback(db);
					internal_nul(c);
					goto fields;
				}
				const char *ev[1] = {ref};
				PGresult *r = mh_q(db, "SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)", 1, ev,
						   nullptr);
				if (!mh_db_ok(r) || PQntuples(r) != 1) {
					free(ref);
					mh_db_error(c, r);
					PQclear(r);
					mh_db_rollback(db);
					goto fields;
				}
				bool exists = mh_db_bool(r, 0, 0);
				PQclear(r);
				if (!exists) {
					mh_buf m;
					mh_buf_init(&m, 0);
					mh_buf_puts(&m, "référence RTK inconnue : ");
					mh_buf_put(&m, ref, l);
					free(ref);
					mh_db_rollback(db);
					mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
						     mh_buf_failed(&m) ? "référence RTK inconnue" : m.data, 0);
					mh_buf_free(&m);
					goto fields;
				}
			}
			const char *pv[2] = {mp, l ? ref : nullptr};
			int rc = STEP(mpnul,
				      mh_q(db, "UPDATE bases SET rtk_reference = $2, updated_at = now() WHERE mountpoint = $1",
					   2, pv, nullptr));
			free(ref);
			if (rc != 0)
				goto fields;
		}
		if (f[U_RESET].present && f[U_RESET].b) {
			/* Propre au hub C : la 1005 donne la position de l'antenne, jamais le repère au sol
			 * (point_reference.h). Un point donné dans la même demande est gardé. */
			const char *pv[2] = {mp, f[U_POINT].present ? "true" : "false"};
			if (STEP(mpnul,
				 mh_q(db,
				      "UPDATE bases SET (ref_x, ref_y, ref_z, ref_source) = (\n"
				      "                   SELECT p.x, p.y, p.z, 'rtcm1005' FROM base_positions p\n"
				      "                    WHERE p.mountpoint = $1 AND p.source = 'rtcm1005' ORDER BY p.at DESC LIMIT 1), updated_at = now(),\n"
				      "                   ref_point = CASE WHEN $2::boolean THEN ref_point ELSE NULLIF(ref_point, 'marker') END\n"
				      "                 WHERE mountpoint = $1",
				      2, pv, nullptr)) != 0)
				goto fields;
		}
		if (f[U_RX].present && f[U_RY].present && f[U_RZ].present) {
			double x = f[U_RX].d, y = f[U_RY].d, z = f[U_RZ].d;
			double rr = sqrt(x * x + y * y + z * z);
			if (!(rr >= 6300000.0 && rr <= 6400000.0))
				BAD("position de référence ECEF invalide");
			char tx[40], ty[40], tz[40];
			f64s(x, tx);
			f64s(y, ty);
			f64s(z, tz);
			const char *pv[4] = {mp, tx, ty, tz};
			if (STEP(mpnul,
				 mh_q(db,
				      "UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = 'manual', updated_at = now() WHERE mountpoint = $1",
				      4, pv, nullptr)) != 0)
				goto fields;
		}
		/* Propre au hub C (repere_reference.h). Après la position, dont l'écriture efface l'ancienne date. */
		int vit = f[U_VX].present + f[U_VY].present + f[U_VZ].present;
		if (vit && !f[U_EPOQUE].present)
			BAD("vitesse de la position : donner aussi sa date (ref_epoch)");
		if (f[U_EPOQUE].present) {
			double an = f[U_EPOQUE].d, v[3] = {f[U_VX].d, f[U_VY].d, f[U_VZ].d};
			if (vit != 0 && vit != 3)
				BAD("vitesse de la position : donner ref_vx, ref_vy et ref_vz ensemble");
			if (an != 0.0 && !(an >= MH_REF_EPOQUE_MIN && an <= annee_decimale() + 0.01))
				BAD("date de la position : année décimale entre 1980 et aujourd'hui (2019.5 pour le milieu de "
				    "2019), ou 0 pour l'effacer");
			if (vit && an == 0.0)
				BAD("vitesse de la position : donner aussi sa date (ref_epoch)");
			for (int k = 0; vit && k < 3; k++)
				if (!(fabs(v[k]) <= MH_REF_VITESSE_MAX))
					BAD("vitesse de la position : mètres par an, 0,5 au plus par axe");
			char te[40], tv[3][40];
			f64s(an, te);
			for (int k = 0; k < 3; k++)
				f64s(v[k], tv[k]);
			const char *pv[5] = {mp, an != 0.0 ? te : nullptr, vit ? tv[0] : nullptr, vit ? tv[1] : nullptr,
					     vit ? tv[2] : nullptr};
			PGresult *r = mpnul ? nullptr : mh_q(db, SQL_REPERE_DATER, 5, pv, nullptr);
			bool sans = r && mh_db_ok(r) && !strcmp(PQcmdTuples(r), "0") && an != 0.0;
			if (sans) {
				PQclear(r);
				BAD("date de la position : cette base n'a pas encore de position de référence");
			}
			if (STEP(mpnul, r) != 0)
				goto fields;
		}
	}
	if (near.demande) {
		mh_buf un;
		mh_buf_init(&un, 0);
		char *noms[1] = {(char *)(uintptr_t)mp};
		mh_pg_text_array(noms, &mpl, 1, &un);
		int64_t ecartees;
		int rc = -1;
		if (mpnul || mh_buf_failed(&un)) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, mpnul ? "octet nul dans un texte" : "mémoire", 0);
		} else {
			rc = near_existe(c, db, mp);
			if (rc == 0)
				rc = mh_near_appliquer(c, db, &near, un.data, 1, mp, u.id, &near_changees, &ecartees);
		}
		mh_buf_free(&un);
		if (rc != 0)
			goto fields;
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto fields;
	}
	if (f[U_VPN].present && !f[U_VPN].b && !mpnul) {
		mh_buf k;
		mh_buf_init(&k, 0);
		mh_buf_puts(&k, "vpn:outside:");
		mh_buf_put(&k, mp, mpl);
		if (!mh_buf_failed(&k))
			mh_alert_resolve(db, k.data);
		mh_buf_free(&k);
	}
	char err[512] = "";
	int sync = mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	if (sync < 0)
		mh_info("configuration du caster après modification : %s", err);
	mh_near_journal(db, &near, near_changees, u.id);
	json_t *b;
	if (mh_bases_load(c, db, mp, mpl, &b) == 0 && mh_near_joindre_ou_liberer(c, db, b, mp) == 0) {
		/* Enregistré n'est pas appliqué (propre au hub C) : dit dès que le caster n'a pas suivi. */
		if (near.demande || sync < 0)
			mh_near_dire_caster(&c->app->cfg, b, &u, sync, err);
		mh_resp_json(c, 200, b);
		/* Journal des bases (propre au hub C, désactivé par défaut) : auteur de la référence. */
		bool xyz = f[U_RX].present && f[U_RY].present && f[U_RZ].present;
		if (operator && (xyz || (f[U_RESET].present && f[U_RESET].b)))
			mh_base_journal_noter(db, mp, mpl, "reference_set", u.id,
					      xyz ? "position de référence saisie" : "position de référence reprise du message 1005",
					      json_pack("{s:s}", "source", xyz ? "manual" : "rtcm1005"));
	}
fields:
	json_decref(near_changees);
	mh_near_demande_liberer(&near);
	mh_fields_free(f, U_N);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

#undef SET
#undef SET_STR
#undef SET_BOOL
#undef SET_F64
#undef BAD

/* ------------------------------------------------------------------ POST /api/v1/bases/bulk */

void mh_bases_filtre(mh_field q[MH_BASES_FILTRE_N])
{
	static const mh_field Q[MH_BASES_FILTRE_N] = {
		{.name = "origin", .type = MH_T_OPT_STR}, {.name = "state", .type = MH_T_OPT_STR},
		{.name = "q", .type = MH_T_OPT_STR},	  {.name = "qc", .type = MH_T_OPT_BOOL},
		{.name = "bench", .type = MH_T_OPT_STR},  {.name = "limit", .type = MH_T_OPT_I64},
		{.name = "offset", .type = MH_T_OPT_I64}};
	memcpy(q, Q, sizeof Q);
}

void mh_bases_choix_liberer(mh_bases_choix *ch)
{
	if (ch->a_moi) {
		for (size_t i = 0; i < ch->n; i++)
			free(ch->mps[i]);
		free(ch->mps);
		free(ch->mpl);
	}
	*ch = (mh_bases_choix){0};
}

int mh_bases_choisir(mh_ctx *c, mh_db *db, const mh_field *noms, const mh_field *filtre,
		     const mh_field q[MH_BASES_FILTRE_N], mh_bases_choix *out)
{
	*out = (mh_bases_choix){0};
	if (noms->present && noms->nsv > 0) {
		out->mps = noms->sv;
		out->mpl = noms->svl;
		out->n = noms->nsv;
	} else if (filtre->present) {
		for (int k = 0; k < 5; k++)
			if (q[k].present && q[k].type == MH_T_OPT_STR && nul(q[k].s, q[k].len)) {
				internal_nul(c);
				return -1;
			}
		const char *v[5] = {opt(&q[0]), opt(&q[1]), opt(&q[2]), q[3].present ? bools(q[3].b) : nullptr,
				    opt(&q[4])};
		PGresult *r = mh_q(db,
				   "SELECT mountpoint FROM bases b WHERE ($1::text IS NULL OR b.origin = $1) AND ($2::text IS NULL OR b.state = $2)\n"
				   "             AND ($3::text IS NULL OR b.mountpoint ILIKE '%' || $3 || '%' OR b.identifier ILIKE '%' || $3 || '%')\n"
				   "             AND ($4::bool IS NULL OR b.qc_enabled = $4) AND ($5::text IS NULL OR b.bench = $5)",
				   5, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			return -1;
		}
		size_t n = (size_t)PQntuples(r);
		out->a_moi = true;
		out->mps = n ? calloc(n, sizeof *out->mps) : nullptr;
		out->mpl = n ? calloc(n, sizeof *out->mpl) : nullptr;
		if (n && (!out->mps || !out->mpl)) {
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			return -1;
		}
		for (size_t i = 0; i < n; i++) {
			out->mpl[i] = (size_t)PQgetlength(r, (int)i, 0);
			if (!(out->mps[i] = strndup(PQgetvalue(r, (int)i, 0), out->mpl[i]))) {
				PQclear(r);
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
				return -1;
			}
			out->n = i + 1;
		}
		PQclear(r);
	} else {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoints ou filter requis", 0);
		return -1;
	}
	if (out->n > MH_BASES_LOT_MAX) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "5000 bases au plus par action", 0);
		return -1;
	}
	return 0;
}

void mh_h_bases_bulk(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field q[MH_BASES_FILTRE_N];
	mh_bases_filtre(q);
	enum { S_QC, S_PPP, S_GINAN, S_RTK, S_VBS, S_VPN, S_NEAR, S_NEAR_MOTIF, S_N };
	mh_field set[S_N] = {{.name = "qc_enabled", .type = MH_T_OPT_BOOL},
			     {.name = "ppp_enabled", .type = MH_T_OPT_BOOL},
			     {.name = "ginan_enabled", .type = MH_T_OPT_BOOL},
			     {.name = "rtk_enabled", .type = MH_T_OPT_BOOL},
			     {.name = "vbs_excluded", .type = MH_T_OPT_BOOL},
			     {.name = "vpn_required", .type = MH_T_OPT_BOOL},
			     {.name = "near_excluded", .type = MH_T_OPT_BOOL, .c_seul = true},
			     {.name = "near_reason", .type = MH_T_OPT_STR, .c_seul = true}};
	mh_field f[3] = {{.name = "mountpoints", .type = MH_T_OPT_STRVEC},
			 {.name = "filter", .type = MH_T_OPT_STRUCT, .sub = q, .nsub = MH_BASES_FILTRE_N, .sub_name = "ListQuery"},
			 {.name = "set", .type = MH_T_STRUCT, .sub = set, .nsub = S_N, .sub_name = "BulkSet"}};
	mh_bases_choix ch = {0};
	mh_near_demande near = {0};
	json_t *near_changees = nullptr;
	int64_t near_ecartees = 0;
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "BulkBody", f, 3) != 0)
		goto done;
	if (u.role < MH_ROLE_OPERATOR) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto fields;
	}
	if (mh_near_demande_lire(c, &set[S_NEAR], &set[S_NEAR_MOTIF], &near) != 0)
		goto fields;
	if (mh_bases_choisir(c, db, &f[0], &f[1], q, &ch) != 0)
		goto fields;
	char **mps = ch.mps;
	const size_t *mpl = ch.mpl, nmps = ch.n;
	bool anynul = false;
	for (size_t i = 0; i < nmps; i++)
		anynul = anynul || nul(mps[i], mpl[i]);
	mh_pg_text_array(mps, mpl, nmps, &arr);
	if (mh_buf_failed(&arr)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto fields;
	}
	uint64_t n = 0;
	const unsigned types[2] = {MH_OID_TEXT_ARRAY, 16u /* bool */};
#define BULK(COL, F)                                                                                   \
	do {                                                                                           \
		if (set[F].present) {                                                                  \
			const char *pv_[2] = {arr.data, bools(set[F].b)};                              \
			if (anynul) {                                                                  \
				mh_db_rollback(db);                                                    \
				internal_nul(c);                                                       \
				goto fields;                                                           \
			}                                                                              \
			PGresult *r_ = mh_qt(db,                                                       \
					     "UPDATE bases SET " COL " = $2, updated_at = now() WHERE mountpoint = ANY($1) AND " COL \
					     " IS DISTINCT FROM $2",                                   \
					     2, pv_, nullptr, types);                                  \
			if (mh_db_ok(r_)) {                                                            \
				uint64_t k_ = strtoull(PQcmdTuples(r_), nullptr, 10);                  \
				n = k_ > n ? k_ : n;                                                   \
			}                                                                              \
			if (mh_tx_step(c, db, r_) != 0)                                                \
				goto fields;                                                           \
		}                                                                                      \
	} while (0)
	BULK("qc_enabled", S_QC);
	BULK("ppp_enabled", S_PPP);
	BULK("ginan_enabled", S_GINAN);
	BULK("rtk_enabled", S_RTK);
	BULK("vbs_excluded", S_VBS);
	BULK("vpn_required", S_VPN);
#undef BULK
	/* NEAR (propre au hub C, routes_near.h). */
	if (near.demande) {
		if (anynul) {
			mh_db_rollback(db);
			internal_nul(c);
			goto fields;
		}
		if (mh_near_appliquer(c, db, &near, arr.data, nmps, nullptr, u.id, &near_changees, &near_ecartees) != 0)
			goto fields;
		uint64_t k = json_array_size(near_changees);
		n = k > n ? k : n;
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto fields;
	}
	if (set[S_VPN].present && !set[S_VPN].b)
		for (size_t i = 0; i < nmps; i++) {
			if (nul(mps[i], mpl[i]))
				continue;
			mh_buf k;
			mh_buf_init(&k, 0);
			mh_buf_puts(&k, "vpn:outside:");
			mh_buf_put(&k, mps[i], mpl[i]);
			if (!mh_buf_failed(&k))
				mh_alert_resolve(db, k.data);
			mh_buf_free(&k);
		}
	char err[512] = "";
	int sync = mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	if (sync < 0)
		mh_info("configuration du caster après action groupée : %s", err);
	mh_info("action groupée sur les bases (%zu bases, %" PRIu64 " changées)", nmps, n);
	json_t *doc = json_pack("{s:I, s:I}", "selected", (json_int_t)nmps, "changed", (json_int_t)n);
	if (doc && near.demande) {
		mh_near_journal(db, &near, near_changees, u.id);
		json_object_set_new(doc, "near", json_pack("{s:O, s:I}", "changed", near_changees, "skipped",
							   (json_int_t)near_ecartees));
	}
	/* Enregistré n'est pas appliqué (propre au hub C) : dit dès que le caster n'a pas suivi. */
	if (doc && (near.demande || sync < 0))
		mh_near_dire_caster(&c->app->cfg, doc, &u, sync, err);
	mh_resp_json(c, 200, doc);
fields:
	mh_bases_choix_liberer(&ch);
	mh_near_demande_liberer(&near);
	json_decref(near_changees);
	mh_fields_free(f, 3);
done:
	mh_buf_free(&arr);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ état, archivage */

/* bases::caster_followup, détaché du chemin de réponse. */
struct followup {
	char *mp;
	size_t mpl;
	char state[16];
};

static void followup_free(void *p)
{
	struct followup *f = p;
	free(f->mp);
	free(f);
}

static void caster_followup(mh_app *app, void *arg)
{
	struct followup *f = arg;
	mh_db *db = mh_db_acquire(app->db, 10000);
	char err[512] = "base injoignable";
	if (!db || mh_caster_sync(db, &app->cfg, err, sizeof err) < 0)
		mh_warn("configuration du caster après changement d'état de %s : %s", f->mp, err);
	if (!db || (strcmp(f->state, "quarantine") != 0 && strcmp(f->state, "archived") != 0))
		goto out;
	const char *v[1] = {f->mp};
	PGresult *r = mh_q(db, "SELECT state FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	bool same = mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) &&
		    !strcmp(PQgetvalue(r, 0, 0), f->state);
	PQclear(r);
	/* Pas de connexion gardée pendant les appels au caster (comme le Rust, qui la rend). */
	mh_db_release(app->db, db);
	db = nullptr;
	if (!same)
		goto out;
	mh_cnet net;
	if (mh_mapi_net(&app->cfg, &net, err, sizeof err) != 0)
		goto out;
	for (size_t i = 0; i < net.n; i++) {
		const mh_cnet_session *s = &net.v[i];
		if (!mh_ostr_eq(s->kind, "source", 6) || !mh_ostr_eq(s->mountpoint, f->mp, f->mpl))
			continue;
		if (mh_mapi_drop(&app->cfg, s->id, nullptr, err, sizeof err) != 0)
			mh_warn("coupure de la source %s (session %" PRId64 ") : %s", f->mp, s->id, err);
	}
	mh_cnet_free(&net);
out:
	if (db)
		mh_db_release(app->db, db);
}

/* Une 1005 ou 1006 répétée à l'identique reste récente : la date du changement de
 * coordonnées dans base_positions ne donne pas celle de la dernière trame. Les mêmes six colonnes
 * ouvrent la liste et la relecture sous verrou à la mise en service. */
#define ATTENTE_POSITION "b.lat,b.lon,a.x_1005,a.y_1005,a.z_1005," \
	" a.recu_1005>=a.since AND a.recu_1005>now()-interval '2 minutes' AND a.recu_1005<=clock_timestamp()"

typedef struct {
	gc_llh recue;
	double km;
	const char *refus;
} position_attente;

static position_attente attente_evaluer(const PGresult *r, int i)
{
	position_attente p = {.recue.lat = NAN, .km = NAN};
	if (PQgetisnull(r, i, 2) || PQgetisnull(r, i, 3) || PQgetisnull(r, i, 4) || !mh_db_bool(r, i, 5)) {
		p.refus = "aucune position 1005 ou 1006 récente";
		return p;
	}
	gc_ecef xyz = {strtod(PQgetvalue(r, i, 2), nullptr), strtod(PQgetvalue(r, i, 3), nullptr),
		       strtod(PQgetvalue(r, i, 4), nullptr)};
	gc_llh l = gc_ecef_to_llh(xyz);
	if (!isfinite(l.lat) || !isfinite(l.lon) || !isfinite(l.h) || l.h < -1000 || l.h > 15000) {
		p.refus = "position 1005 ou 1006 incohérente";
		return p;
	}
	p.recue = l;
	if (!PQgetisnull(r, i, 0) && !PQgetisnull(r, i, 1)) {
		double a = gc_to_radians(strtod(PQgetvalue(r, i, 0), nullptr)), b = gc_to_radians(l.lat);
		double dy = sin((a - b)/2), dx = sin(gc_to_radians(strtod(PQgetvalue(r, i, 1), nullptr)-l.lon)/2);
		p.km = 12742 * asin(sqrt(fmin(1, dy * dy + cos(a) * cos(b) * dx * dx)));
		if (!isfinite(p.km) || p.km > 5)
			p.refus = "position reçue à plus de 5 km de la position déclarée";
	}
	return p;
}

/* `publier` : la position reçue remplace aussi celle de la table des sources. L'appairage n'en donne qu'une
 * approchée, au centième de degré : jusqu'à près de 800 m d'écart, trop pour entrer dans NEAR (near.h). */
static const char *attente_position(mh_db *db, const char *mp, bool publier)
{
	const char *v[] = {mp};
	PGresult *r = mh_q(db, "SELECT " ATTENTE_POSITION " FROM base_attente a JOIN bases b USING(mountpoint)"
				" WHERE b.state='validation' AND a.mountpoint=$1 FOR UPDATE OF a", 1, v, nullptr);
	bool ok = mh_db_ok(r);
	if (!ok || !PQntuples(r)) {
		PQclear(r);
		return ok ? nullptr : "position illisible";
	}
	position_attente p = attente_evaluer(r, 0);
	const char *refus = p.refus;
	if (!refus) {
		char la[40], lo[40];
		f64s(p.recue.lat, la);
		f64s(p.recue.lon, lo);
		const char *a[] = {mp, PQgetvalue(r, 0, 2), PQgetvalue(r, 0, 3), PQgetvalue(r, 0, 4), la, lo, publier ? "t" : "f"};
		PGresult *u = mh_q(db,"WITH accord AS (DELETE FROM base_attente WHERE mountpoint=$1 RETURNING mountpoint),"
			" trace AS (INSERT INTO moderation_log(action,target,details)"
			" SELECT 'base_service',mountpoint,'{\"source\":\"rtcm1005\"}'::jsonb FROM accord)"
			" UPDATE bases SET ref_x=$2,ref_y=$3,ref_z=$4,ref_source='rtcm1005',"
			"ref_point=NULLIF(ref_point,'marker'),lat=CASE WHEN $7 THEN $5 ELSE coalesce(lat,$5) END,"
			"lon=CASE WHEN $7 THEN $6 ELSE coalesce(lon,$6) END "
			"WHERE mountpoint=$1 AND state='validation'", 7, a, nullptr);
		if (!mh_db_ok(u) || strcmp(PQcmdTuples(u),"1"))
			refus = "référence non enregistrée";
		PQclear(u);
	}
	PQclear(r);
	return refus;
}

json_t *mh_attente_liste(mh_db *db)
{
	enum { MP = 6, AUTO_SERVICE, PPP, VOISINS, SITUATION, MER };
	PGresult *r = mh_q(db,"SELECT " ATTENTE_POSITION ", a.mountpoint,a.apres_position,"
		" CASE WHEN p.status='fixed' AND p.at>=a.since THEN sqrt(p.de*p.de+p.dn*p.dn+p.du*p.du) END,"
		" CASE WHEN n.identifiable AND n.updated_at>=a.since THEN sqrt(n.de*n.de+n.dn*n.dn+n.du*n.du) END,"
		" s.situation, " MH_BR_MER_ACTIVE
		" FROM base_attente a JOIN bases b USING(mountpoint) LEFT JOIN base_ppp_state p USING(mountpoint)"
		" LEFT JOIN base_network n USING(mountpoint) LEFT JOIN base_situation s USING(mountpoint)"
		" WHERE b.state='validation' ORDER BY a.since,a.mountpoint",
		0, nullptr, nullptr);
	json_t *liste = mh_db_ok(r) ? json_array() : nullptr;
	for (int i = 0; liste && i < PQntuples(r); ++i) {
		const char *mp = PQgetvalue(r, i, MP);
		json_t *j = json_pack("{s:s,s:b}","mountpoint", mp,"automatic_service", mh_db_bool(r, i, AUTO_SERVICE));
		for (int k = PPP; k <= VOISINS; ++k)
			if (!PQgetisnull(r, i, k)) {
				double ecart = strtod(PQgetvalue(r, i, k), nullptr);
				if (isfinite(ecart))
					json_object_set_new(j, k == PPP ? "ppp_m" : "neighbours_m", json_real(ecart));
			}
		position_attente p = attente_evaluer(r, i);
		if (isfinite(p.recue.lat)) {
			json_object_set_new(j, "lat", json_real(p.recue.lat));
			json_object_set_new(j, "lon", json_real(p.recue.lon));
		}
		if (isfinite(p.km))
			json_object_set_new(j, "distance_km", json_real(p.km));
		const char *refus = p.refus;
		if (!refus && mh_db_bool(r, i, MER) && !PQgetisnull(r, i, 0) && !PQgetisnull(r, i, 1)) {
			const char *sit = PQgetisnull(r, i, SITUATION) ? nullptr : PQgetvalue(r, i, SITUATION);
			refus = mh_br_refus_mer_position(strtod(PQgetvalue(r, i, 0), nullptr),
							strtod(PQgetvalue(r, i, 1), nullptr), sit);
		}
		if (refus)
			json_object_set_new(j,"reason", json_string(refus));
		json_array_append_new(liste, j);
	}
	PQclear(r);
	return liste;
}

void mh_attente_suivre(mh_app *app, void *arg)
{
	(void)arg;
	mh_db *db = mh_db_acquire(app->db, 1000);
	if (!db)
		return;
	PGresult *r = mh_q(db,"SELECT mountpoint FROM bases_en_attente WHERE apres_position", 0, nullptr, nullptr);
	bool mis = false;
	for (int i = 0;mh_db_ok(r) && i < PQntuples(r) && !mh_fond_arret_demande(); ++i) {
		const char *mp = PQgetvalue(r, i, 0);
		const char *v[] = {mp};
		if (mh_db_begin(db))
			break;
		PGresult *q = mh_q(db,"SELECT 1 FROM bases b JOIN base_attente a USING(mountpoint)"
			" WHERE b.mountpoint=$1 AND b.state='validation' AND a.apres_position FOR UPDATE OF b SKIP LOCKED",
			1, v, nullptr);
		bool ok = mh_db_ok(q) && PQntuples(q) == 1;
		PQclear(q);
		if (!ok || attente_position(db, mp, true) || mh_br_refus_mer(db, mp, strlen(mp))) {
			mh_db_rollback(db);
			continue;
		}
		q = mh_q(db, "UPDATE bases SET state='active',updated_at=now() WHERE mountpoint=$1", 1, v, nullptr);
		ok = mh_db_ok(q);
		PQclear(q);
		/* Personne ne l'a regardée : joignable par son nom, mais NEAR attend le contrôle de sa position. */
		if (!ok || mh_near_attendre(db, mp, MH_NEAR_A_CONTROLER, nullptr) < 0 || mh_db_commit(db))
			mh_db_rollback(db);
		else
			mis = true;
	}
	PQclear(r);
	if (mis) {
		char err[256];
		if (mh_caster_sync(db, &app->cfg, err, sizeof err)<0)
			mh_warn("mise en service : rechargement du caster en attente");
	}
	mh_db_release(app->db, db);
}

/* bases::set_state_inner, plus la règle de validation (bases_validation.h, propre au hub C) : état
 * courant verrouillé, passage refusé (409) d'une base non validée vers active ou degraded sans
 * l'action de validation ; un retour « à valider » oublie l'état d'avant noté par la surveillance. */
void mh_bases_set_state_inner(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, const char *state,
			    size_t sl, const char *reason, bool peut_valider, int64_t compte, char from[16])
{
	if (from)
		from[0] = 0;
	if (!known_state(state, sl)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "état inconnu", 0);
		return;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		return;
	}
	const char *rv[1] = {reason};
	if (mh_tx_step(c, db,
		       mh_q(db, "SELECT set_config('hub.actor', 'operator', true), set_config('hub.reason', $1, true)",
			    1, rv, nullptr)) != 0)
		return;
	if (nul(mp, mpl)) {
		mh_db_rollback(db);
		internal_nul(c);
		return;
	}
	const char *uv[2] = {mp, state};
	PGresult *r = mh_q(db, "SELECT state FROM bases WHERE mountpoint = $1 FOR UPDATE", 1, uv, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		mh_db_rollback(db);
		return;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return;
	}
	char courant[16];
	snprintf(courant, sizeof courant, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	if (from)
		snprintf(from, 16, "%s", courant);
	char avant[16] = "";
	if (mh_bases_en_pause(courant)) {
		r = mh_q(db, SQL_BASES_AVANT_PAUSE, 1, uv, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			mh_db_rollback(db);
			return;
		}
		if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0))
			snprintf(avant, sizeof avant, "%s", PQgetvalue(r, 0, 0));
		PQclear(r);
	}
	const char *refus = mh_bases_transition_refus(courant, avant[0] ? avant : nullptr, state, peut_valider);
	/* Règle « mer » des bases (bases_regles.h, propre au hub C) : une base en mer non déclarée reste
	 * en validation. */
	if (!refus && !strcmp(courant, "validation") && (!strcmp(state, "active") || !strcmp(state, "degraded")))
		refus = attente_position(db, mp, false);
	if (!refus && !strcmp(courant, "validation") && (!strcmp(state, "active") || !strcmp(state, "degraded")))
		refus = mh_br_refus_mer(db, mp, mpl);
	if (refus) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, refus, 0);
		return;
	}
	if (!strcmp(courant, "validation") && !strcmp(state, "archived")) {
		r = mh_q(db, "WITH arret AS (UPDATE base_attente SET apres_position=false WHERE mountpoint=$1 RETURNING mountpoint),"
			" jetons AS (UPDATE station_tokens SET revoked_at=now() WHERE revoked_at IS NULL AND mountpoint IN (SELECT * FROM arret)),"
			" cles AS (UPDATE station_cles SET revoked_at=now(),deliee=true"
			" WHERE revoked_at IS NULL AND mountpoint IN (SELECT * FROM arret))"
			" UPDATE bases SET api_token_hash=NULL,source_password=NULL WHERE mountpoint IN (SELECT * FROM arret)",
			1,uv,nullptr);
		if (mh_tx_step(c,db,r))
			return;
	}
	r = mh_q(db, "UPDATE bases SET state = $2, updated_at = now() WHERE mountpoint = $1", 2, uv, nullptr);
	if (mh_tx_step(c, db, r) != 0)
		return;
	/* Mise en service à la main d'une base qui l'avait été automatiquement : un opérateur l'a regardée. */
	char acteur[32];
	mh_i64s(compte, acteur);
	if (!strcmp(courant, "validation") && (!strcmp(state, "active") || !strcmp(state, "degraded")) &&
	    mh_near_confirmee(db, mp, MH_NEAR_A_CONTROLER, acteur) < 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	/* Une base revenue « à valider » attend un nouveau clic de mise en service : l'accord donné à
	 * l'appairage ne vaut plus. */
	if (!strcmp(state, "validation") && strcmp(courant, "validation") &&
	    mh_tx_step(c, db, mh_q(db, "UPDATE base_attente SET apres_position=false WHERE mountpoint=$1", 1, uv, nullptr)) != 0)
		return;
	/* Retour « à valider » : la surveillance ne doit plus pouvoir la rétablir « active ». */
	if (!strcmp(state, "validation") &&
	    mh_tx_step(c, db,
		       mh_q(db, "UPDATE base_watch SET prior_state = NULL, last_action = NULL WHERE mountpoint = $1", 1,
			    uv, nullptr)) != 0)
		return;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		return;
	}
	/* Base archivée (propre au hub C, bases_absentes.h) : ses alertes ouvertes sont closes tout de
	 * suite, avec la raison « base archivée » (mh-poller fait de même à la minute pour un archivage
	 * fait hors du hub). */
	if (!strcmp(state, "archived")) {
		PGresult *fa = mh_q(db, MH_BA_SQL_FERMER_ALERTES, 1, uv, nullptr);
		if (!mh_db_ok(fa))
			mh_warn("alertes de la base archivée %s : %s", mp, fa ? PQresultErrorMessage(fa) : "base");
		else if (PQntuples(fa) > 0)
			mh_info("base %s archivée : %d alerte(s) ouverte(s) closes", mp, PQntuples(fa));
		PQclear(fa);
	}
	struct followup *fu = calloc(1, sizeof *fu);
	if (fu && (fu->mp = strndup(mp, mpl))) {
		fu->mpl = mpl;
		snprintf(fu->state, sizeof fu->state, "%s", state);
		if (mh_fond_lancer(c->app, caster_followup, fu, followup_free) != 0)
			mh_warn("suite vers le caster de %s non lancée", mp);
	} else {
		free(fu);
	}
	/* Événement de journal : ouvert puis clos aussitôt. */
	mh_buf key, msg;
	mh_buf_init(&key, 0);
	mh_buf_init(&msg, 0);
	mh_buf_putf(&key, "base:state:%s:%s:%lld", mp, state, (long long)time(nullptr));
	mh_buf_putf(&msg, "état → %s", state);
	if (!mh_buf_failed(&key) && !mh_buf_failed(&msg)) {
		mh_alert_raise_mp(db, key.data, "info", "base", mp, msg.data);
		mh_alert_resolve(db, key.data);
	}
	mh_buf_free(&key);
	mh_buf_free(&msg);
	json_t *b;
	if (mh_bases_load(c, db, mp, mpl, &b) == 0)
		mh_resp_json(c, 200, b);
}

/* DELETE /api/v1/bases/{mp} */
void mh_h_bases_archive(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	char from[16] = "";
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	if (u.role < MH_ROLE_OPERATOR)
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	else
		mh_bases_set_state_inner(c, db, mp, mpl, "archived", 8, "archive", false, u.id, from);
	if (c->resp.status == 200) /* journal des bases (propre au hub C, désactivé par défaut) */
		mh_base_journal_noter(db, mp, mpl, "state_set", u.id, "base archivée",
				      json_pack("{s:s, s:s}", "from", from, "to", "archived"));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/bases/{mp}/state */
void mh_h_bases_set_state(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "state", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	char from[16] = "";
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	if (mh_body(c, "StateBody", f, 1) != 0)
		goto done;
	/* Validation (« à valider » → « active ») : action d'un opérateur ou d'un administrateur. */
	if (u.role < MH_ROLE_OPERATOR)
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	else
		mh_bases_set_state_inner(c, db, mp, mpl, f[0].s, f[0].len, "manual", true, u.id, from);
	if (c->resp.status == 200) { /* journal des bases (propre au hub C, désactivé par défaut) */
		bool validee = !strcmp(from, "validation") && !strcmp(f[0].s, "active");
		mh_base_journal_noter(db, mp, mpl, "state_set", u.id, validee ? "base validée" : "état de la base changé",
				      json_pack("{s:s, s:s%}", "from", from, "to", f[0].s, f[0].len));
	}
	mh_fields_free(f, 1);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ identifiants de source */

/* POST /api/v1/bases/{mp}/credentials */
void mh_h_bases_regenerate_credentials(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	char pw[17] = "";
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	if (mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto done;
	if (mh_random_token(pw, 16) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto done;
	}
	if (nul(mp, mpl)) {
		internal_nul(c);
		goto done;
	}
	/* Une base déliée qui reçoit un mot de passe est confiée à un autre équipement : son ancienne
	 * Station ne la retrouve plus, même si cette publication est coupée ensuite. */
	const char *v[2] = {mp, pw};
	PGresult *r = mh_q(db,
			   "WITH cles AS (UPDATE station_cles SET deliee = false WHERE mountpoint = $1 AND deliee)"
			   " UPDATE bases SET source_user = mountpoint, source_password = $2, updated_at = now() WHERE mountpoint = $1 AND origin = 'local'",
			   2, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool none = !strcmp(PQcmdTuples(r), "0");
	PQclear(r);
	if (none) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "seules les bases locales ont des identifiants de source", 0);
		goto done;
	}
	/* Le nouveau mot de passe est déjà écrit en base : il est toujours rendu, même si le caster
	 * n'a pas pu être mis à jour (sinon il serait perdu sans que personne l'ait vu, défaut du Rust
	 * qui répond 502 ici). Les fichiers du caster restent marqués « à recharger » et la tâche de
	 * la minute (mh_poll_minute) refait la synchronisation : l'avertissement le dit. */
	char err[512];
	bool reloaded = mh_caster_repris(mh_caster_sync(db, &c->app->cfg, err, sizeof err), "source.auth");
	if (!reloaded)
		mh_warn("identifiants de source de %.*s : caster pas encore à jour : %s", (int)mpl, mp, err);
	json_t *doc = json_pack("{s:s%, s:s%, s:s, s:b}", "mountpoint", mp, mpl, "user", mp, mpl, "password", pw,
				"caster_reloaded", reloaded);
	if (doc && !reloaded &&
	    json_object_set_new(doc, "warning",
				json_string("caster pas encore à jour : nouvel essai automatique dans la minute ; "
					    "l'ancien mot de passe peut encore servir d'ici là")) != 0) {
		json_decref(doc);
		doc = nullptr;
	}
	if (!doc) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, doc);
done:
	mh_wipe(pw, sizeof pw);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ POST /api/v1/benches */

void mh_h_bases_create_bench(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[3] = {{.name = "name", .type = MH_T_STR},
			 {.name = "description", .type = MH_T_OPT_STR},
			 {.name = "mountpoints", .type = MH_T_OPT_STRVEC}};
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewBench", f, 3) != 0)
		goto done;
	if (u.role < MH_ROLE_OPERATOR) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto fields;
	}
	if (!mh_valid_mountpoint(f[0].s, f[0].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "nom de banc invalide", 0);
		goto fields;
	}
	if (f[1].present && nul(f[1].s, f[1].len)) {
		internal_nul(c);
		goto fields;
	}
	const char *v[2] = {f[0].s, f[1].present ? f[1].s : ""};
	PGresult *r = mh_q(db,
			   "INSERT INTO benches (name, description) VALUES ($1, $2) ON CONFLICT (name) DO UPDATE SET description = EXCLUDED.description",
			   2, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	PQclear(r);
	if (f[2].present) {
		for (size_t i = 0; i < f[2].nsv; i++)
			if (nul(f[2].sv[i], f[2].svl[i])) {
				internal_nul(c);
				goto fields;
			}
		mh_pg_text_array(f[2].sv, f[2].svl, f[2].nsv, &arr);
		if (mh_buf_failed(&arr)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto fields;
		}
		const char *uv[2] = {f[0].s, arr.data};
		const unsigned types[2] = {0, MH_OID_TEXT_ARRAY};
		r = mh_qt(db, "UPDATE bases SET bench = $1, qc_enabled = true WHERE mountpoint = ANY($2)", 2, uv, nullptr,
			  types);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto fields;
		}
		PQclear(r);
	}
	/* get_bench (require_staff déjà acquis) */
	const char *gv[1] = {f[0].s};
	r = mh_q(db, SQL_BENCH_GET, 1, gv, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
	} else if (PQntuples(r) == 0 || PQgetisnull(r, 0, 0)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else {
		json_t *b = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		if (b)
			mh_resp_json(c, 200, b);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	}
	PQclear(r);
fields:
	mh_fields_free(f, 3);
done:
	mh_buf_free(&arr);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
