/*
 * Conversion de crates/hub/src/config.rs : mêmes variables, mêmes défauts, mêmes refus.
 *
 * Lecture des nombres comme Rust (`str::parse`) : pas de blanc, « + » de tête permis, pas
 * d'hexadécimal ; pour les réels, « inf », « infinity » et « nan » (casse ignorée) sont permis.
 * Écart connu : les noms d'hôte de HUB_PUBLIC_URL et HUB_DECIPEDE_URL sont lus par un lecteur
 * d'URL simplifié (schéma://[utilisateur@]hôte[:port]/…), pas par reqwest::Url (pas d'IDNA).
 */
#include "config.h"
#include "maj_adresse.h"
#include "nom_tls.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdbit.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "mh_common.h"

#include "c_port/rtkc_noms.h"

static bool blank(const char *s)
{
	for (; *s; s++)
		if (!(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\v' || *s == '\f'))
			return false;
	return true;
}

/* config::var : présente et non vide une fois les blancs retirés ; rend la valeur brute. */
static const char *var(const char *k)
{
	const char *v = getenv(k);
	return (v && !blank(v)) ? v : nullptr;
}

static char *sdup(const char *s)
{
	return s ? strdup(s) : nullptr;
}

static char *var_or(const char *k, const char *d)
{
	const char *v = var(k);
	return strdup(v ? v : d);
}

/* Renommage rtkc (docs/renommage-rtkc.md) : défauts sous /etc/rtkc et /usr/share/rtkc-hub, repli
 * lu sur l'ancien chemin (/etc/rtkc, /usr/share/rtkc-hub) s'il est le seul présent,
 * avec un avertissement par famille. La variable, quand elle est donnée, passe avant. */
static bool averti_etc, averti_share;

static char *var_or_rtkc(const char *k, const char *nouveau, const char *ancien, bool *averti)
{
	const char *v = var(k);
	return strdup(v ? v : rtkc_chemin_choisir(nouveau, ancien, averti));
}

static int fail(char *err, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static int fail(char *err, size_t n, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, n, fmt, ap);
	va_end(ap);
	return -1;
}

/* Textes de core::num::ParseIntError (Display), que `.parse()?` du Rust écrit après « Error: ». */
#define PIE_EMPTY "cannot parse integer from empty string"
#define PIE_DIGIT "invalid digit found in string"
#define PIE_POS "number too large to fit in target type"
#define PIE_NEG "number too small to fit in target type"

/* u64::from_str borné à `max` (u16, i64…) : nullptr, ou le texte de l'erreur. Un « + » est
 * admis ; un débordement arrête la lecture au chiffre où il survient (from_str_radix). */
static const char *parse_u64_rust_err(const char *s, uint64_t max, bool negative, uint64_t *out)
{
	if (!*s)
		return PIE_EMPTY;
	if ((*s == '+' || *s == '-') && !s[1])
		return PIE_DIGIT;
	if (*s == '+')
		s++;
	uint64_t v = 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9')
			return PIE_DIGIT;
		unsigned d = (unsigned)(*s - '0');
		if (v > (max - d) / 10)
			return negative ? PIE_NEG : PIE_POS;
		v = v * 10 + d;
	}
	*out = v;
	return nullptr;
}

static bool parse_u64_rust(const char *s, uint64_t max, uint64_t *out)
{
	return parse_u64_rust_err(s, max, false, out) == nullptr;
}

/* i64::from_str : nullptr, ou le texte de l'erreur. */
static const char *parse_i64_rust_err(const char *s, int64_t *out)
{
	if (!*s)
		return PIE_EMPTY;
	if ((*s == '+' || *s == '-') && !s[1])
		return PIE_DIGIT;
	bool neg = *s == '-';
	if (neg)
		s++;
	else if (*s == '+')
		s++;
	if (*s == '+' || *s == '-')
		return PIE_DIGIT; /* un seul signe */
	uint64_t v;
	const char *e = parse_u64_rust_err(s, neg ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX, neg, &v);
	if (e)
		return e;
	if (neg)
		*out = v == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)v;
	else
		*out = (int64_t)v;
	return nullptr;
}

static bool parse_f64_rust(const char *s, double *out)
{
	const char *p = s;
	if (*p == '+' || *p == '-')
		p++;
	if (!strcasecmp(p, "inf") || !strcasecmp(p, "infinity") || !strcasecmp(p, "nan")) {
		double v = (p[0] == 'n' || p[0] == 'N') ? NAN : INFINITY;
		*out = (*s == '-') ? -v : v;
		return true;
	}
	/* chiffres [. chiffres] [e [+-] chiffres], au moins un chiffre dans la mantisse */
	size_t digits = 0;
	while (*p >= '0' && *p <= '9') {
		p++;
		digits++;
	}
	if (*p == '.') {
		p++;
		while (*p >= '0' && *p <= '9') {
			p++;
			digits++;
		}
	}
	if (!digits)
		return false;
	if (*p == 'e' || *p == 'E') {
		p++;
		if (*p == '+' || *p == '-')
			p++;
		if (!(*p >= '0' && *p <= '9'))
			return false;
		while (*p >= '0' && *p <= '9')
			p++;
	}
	if (*p)
		return false;
	errno = 0;
	*out = strtod(s, nullptr);
	return true;
}

/* `var_or(k, d).parse()?` du Rust : l'erreur est celle de from_str, sans le nom de la variable
 * (Config::from_env n'ajoute pas de contexte). */
static int get_u16(const char *k, const char *d, uint16_t *out, char *err, size_t n)
{
	const char *v = var(k);
	uint64_t x;
	const char *e = parse_u64_rust_err(v ? v : d, 65535, false, &x);
	if (e)
		return fail(err, n, "%s", e);
	*out = (uint16_t)x;
	return 0;
}

static int get_i64(const char *k, const char *d, int64_t *out, char *err, size_t n)
{
	const char *v = var(k);
	const char *e = parse_i64_rust_err(v ? v : d, out);
	if (e)
		return fail(err, n, "%s", e);
	return 0;
}

static int get_f64(const char *k, const char *d, double *out, char *err, size_t n)
{
	const char *v = var(k);
	const char *s = v ? v : d;
	if (!parse_f64_rust(s, out))
		/* core::num::ParseFloatError */
		return fail(err, n, "%s", *s ? "invalid float literal" : "cannot parse float from empty string");
	return 0;
}

int mh_on_off(const char *v)
{
	char t[16];
	while (*v == ' ' || *v == '\t' || *v == '\n' || *v == '\r')
		v++;
	size_t n = strlen(v);
	while (n && (v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '\n' || v[n - 1] == '\r'))
		n--;
	if (n >= sizeof t)
		return -1;
	for (size_t i = 0; i < n; i++)
		t[i] = (char)((v[i] >= 'A' && v[i] <= 'Z') ? v[i] + 32 : v[i]);
	t[n] = '\0';
	if (!strcmp(t, "on") || !strcmp(t, "1") || !strcmp(t, "yes") || !strcmp(t, "true"))
		return 1;
	if (!strcmp(t, "off") || !strcmp(t, "0") || !strcmp(t, "no") || !strcmp(t, "false"))
		return 0;
	return -1;
}

/* config::list : éléments séparés par des virgules, blancs retirés, vides sautés. */
static int list(const char *k, mh_strlist *out)
{
	const char *v = var(k);
	if (!v)
		return 0;
	size_t len = strlen(v), i = 0;
	while (i <= len) {
		size_t j = i;
		while (j < len && v[j] != ',')
			j++;
		size_t a = i, z = j;
		while (a < z && (v[a] == ' ' || v[a] == '\t' || v[a] == '\n' || v[a] == '\r'))
			a++;
		while (z > a && (v[z - 1] == ' ' || v[z - 1] == '\t' || v[z - 1] == '\n' || v[z - 1] == '\r'))
			z--;
		if (z > a && mh_strlist_push(out, v + a, z - a) != 0)
			return -1;
		i = j + 1;
	}
	return 0;
}

/* Hôte d'une URL « schéma://[utilisateur@]hôte[:port][/…] », en minuscules. */
static int url_host(const char *u, mh_strlist *out)
{
	const char *p = strstr(u, "://");
	if (!p || p == u)
		return 0;
	p += 3;
	size_t n = strcspn(p, "/?#");
	const char *at = memchr(p, '@', n);
	if (at) {
		n -= (size_t)(at + 1 - p);
		p = at + 1;
	}
	size_t h;
	if (n && p[0] == '[') {
		const char *e = memchr(p, ']', n);
		if (!e)
			return 0;
		h = (size_t)(e - p) + 1;
	} else {
		const char *c = memchr(p, ':', n);
		h = c ? (size_t)(c - p) : n;
	}
	if (!h)
		return 0;
	char tmp[256];
	if (h >= sizeof tmp)
		return 0;
	for (size_t i = 0; i < h; i++)
		tmp[i] = (char)((p[i] >= 'A' && p[i] <= 'Z') ? p[i] + 32 : p[i]);
	return mh_strlist_push(out, tmp, h);
}

/* garde::parse_proc_route : passerelles et sous-réseaux reliés du conteneur. */
static void docker_networks(mh_netlist *deny, mh_netlist *passerelles)
{
	if (access("/.dockerenv", F_OK) != 0)
		return;
	FILE *f = fopen("/proc/net/route", "r");
	if (!f)
		return;
	char line[512];
	bool first = true;
	while (fgets(line, sizeof line, f)) {
		if (first) {
			first = false;
			continue;
		}
		char ifc[64];
		unsigned dst, gw, flags, refcnt, use, metric, mask;
		if (sscanf(line, "%63s %x %x %x %u %u %u %x", ifc, &dst, &gw, &flags, &refcnt, &use,
			   &metric, &mask) != 8 ||
		    !strcmp(ifc, "lo"))
			continue;
		char txt[64];
		mh_net net;
		unsigned char *g = (unsigned char *)&gw, *d = (unsigned char *)&dst;
		if (gw) {
			snprintf(txt, sizeof txt, "%u.%u.%u.%u", g[0], g[1], g[2], g[3]);
			if (mh_net_parse(txt, strlen(txt), &net)) {
				mh_net *v = realloc(deny->v, (deny->n + 1) * sizeof *v);
				if (v) {
					deny->v = v;
					deny->v[deny->n++] = net;
				}
				v = realloc(passerelles->v, (passerelles->n + 1) * sizeof *v);
				if (v) {
					passerelles->v = v;
					passerelles->v[passerelles->n++] = net;
				}
			}
		}
		if (dst) {
			snprintf(txt, sizeof txt, "%u.%u.%u.%u/%d", d[0], d[1], d[2], d[3],
				 (int)stdc_count_ones(mask)); /* C23 <stdbit.h> */
			if (mh_net_parse(txt, strlen(txt), &net)) {
				mh_net *v = realloc(deny->v, (deny->n + 1) * sizeof *v);
				if (v) {
					deny->v = v;
					deny->v[deny->n++] = net;
				}
			}
		}
	}
	fclose(f);
}

#define TRY(x)                                                                                     \
	do {                                                                                       \
		if ((x) != 0)                                                                      \
			goto bad;                                                                  \
	} while (0)

int mh_config_from_env(mh_config *c, char *err, size_t n)
{
	memset(c, 0, sizeof *c);
	const char *jwt = var("JWT_SECRET");
	if (!jwt)
		return fail(err, n, "JWT_SECRET manquant (voir .env)");
	if (strlen(jwt) < 32)
		return fail(err, n, "JWT_SECRET doit faire au moins 32 caractères");
	c->jwt_secret = strdup(jwt);
	int ao = mh_on_off(var("HUB_AUTH") ? var("HUB_AUTH") : "on");
	if (ao < 0) {
		fail(err, n, "HUB_AUTH : valeur inconnue (on ou off)");
		goto bad;
	}
	c->auth_off = !ao;
	{
		mh_strlist prof = {0};
		list("COMPOSE_PROFILES", &prof);
		bool pub = var("HUB_FRONTAL_CHECK") != nullptr;
		for (size_t i = 0; i < prof.n; i++)
			pub = pub || !strcmp(prof.v[i], "public");
		mh_strlist_free(&prof);
		if (c->auth_off && pub) {
			fail(err, n,
			     "HUB_AUTH=off refusé : le frontal public (profil « public ») est actif. Le mode "
			     "sans connexion n'est permis que sur un réseau local isolé ; retirer HUB_AUTH=off "
			     "de .env (connexion par compte), puis relancer.");
			goto bad;
		}
	}
	{
		const char *nets = var("HUB_ADMIN_NETWORKS");
		if (!nets)
			nets = "10.0.0.0/8,172.16.0.0/12,192.168.0.0/16";
		if (mh_netlist_parse(nets, &c->admin_allow) < 0)
			goto bad;
		size_t want = 0, len = strlen(nets), i = 0;
		while (i <= len) {
			size_t j = i;
			while (j < len && nets[j] != ',')
				j++;
			{
				bool b = true;
				for (size_t k = i; k < j; k++)
					if (!(nets[k] == ' ' || nets[k] == '\t' || nets[k] == '\n' ||
					      nets[k] == '\r'))
						b = false;
				if (!b)
					want++;
			}
			i = j + 1;
		}
		if (want != c->admin_allow.n) {
			fail(err, n,
			     "HUB_ADMIN_NETWORKS : illisible (réseaux CIDR séparés par des virgules)");
			goto bad;
		}
		const char *tp = getenv("HUB_TRUSTED_PROXIES");
		if (mh_netlist_parse(tp ? tp : "", &c->trusted_proxies) < 0)
			goto bad;
		/* Tunnel WireGuard, réseaux Docker, mandataires : jamais d'administration implicite. */
		char *wg = var_or("WG_SUBNET", "10.88.0");
		char *a = wg, *z = wg + strlen(wg);
		while (*a == ' ' || *a == '\t')
			a++;
		while (z > a && (z[-1] == ' ' || z[-1] == '\t'))
			z--;
		while (z > a && z[-1] == '.')
			z--;
		char tun[128];
		snprintf(tun, sizeof tun, "%.*s.0/24", (int)(z - a), a);
		free(wg);
		mh_net net;
		if (mh_net_parse(tun, strlen(tun), &net)) {
			c->admin_deny.v = malloc(sizeof net);
			if (!c->admin_deny.v)
				goto bad;
			c->admin_deny.v[0] = net;
			c->admin_deny.n = 1;
		}
		docker_networks(&c->admin_deny, &c->passerelles);
		for (size_t k = 0; k < c->trusted_proxies.n; k++) {
			mh_net *v = realloc(c->admin_deny.v, (c->admin_deny.n + 1) * sizeof *v);
			if (!v)
				goto bad;
			c->admin_deny.v = v;
			c->admin_deny.v[c->admin_deny.n++] = c->trusted_proxies.v[k];
		}
	}
	TRY(list("HUB_ALLOWED_HOSTS", &c->allowed_hosts));
	{
		static const char *ks[] = {"PUBLIC_API_NAME", "PUBLIC_NTRIP_NAME", "HUB_PUBLIC_CASTER_HOST"};
		for (size_t k = 0; k < 3; k++)
			if (var(ks[k]))
				TRY(mh_strlist_push(&c->allowed_hosts, var(ks[k]), strlen(var(ks[k]))));
		if (var("HUB_PUBLIC_URL"))
			TRY(url_host(var("HUB_PUBLIC_URL"), &c->allowed_hosts));
		if (var("HUB_DECIPEDE_URL"))
			TRY(url_host(var("HUB_DECIPEDE_URL"), &c->allowed_hosts));
	}
	if (!var("DATABASE_URL")) {
		fail(err, n, "DATABASE_URL manquant");
		goto bad;
	}
	c->database_url = sdup(var("DATABASE_URL"));
	c->caster_host = var_or("CASTER_HOST", "caster");
	TRY(get_u16("CASTER_PORT", "2101", &c->caster_port, err, n));
	if (var("CASTER_ADM_PORT"))
		TRY(get_u16("CASTER_ADM_PORT", "2101", &c->caster_adm_port, err, n));
	else
		c->caster_adm_port = c->caster_port;
	c->mapi_user = var_or("MAPI_USER", "admin");
	if (!var("MAPI_PASSWORD")) {
		fail(err, n, "MAPI_PASSWORD manquant (voir .env)");
		goto bad;
	}
	c->mapi_password = sdup(var("MAPI_PASSWORD"));
	/* Compte de service des clients internes (QC, sondes) sur le caster local ; vide : aucun. */
	c->ntrip_service_password = var("NTRIP_SERVICE_PASSWORD") && *var("NTRIP_SERVICE_PASSWORD")
					    ? sdup(var("NTRIP_SERVICE_PASSWORD"))
					    : nullptr;
	c->caster_config_dir = var_or_rtkc("CASTER_CONFIG_DIR", "/etc/rtkc", "/etc/rtkc", &averti_etc);
	{
		const char *g = var("HUB_GINAN_MODE");
		g = g ? g : "legacy";
		if (!strcmp(g, "legacy"))
			c->ginan_managed = false;
		else if (!strcmp(g, "managed"))
			c->ginan_managed = true;
		else {
			fail(err, n, "HUB_GINAN_MODE must be legacy or managed");
			goto bad;
		}
	}
	{
		const char *h = var("CASTER_AUTH_HASH");
		char t[32];
		h = h ? h : "sha512";
		size_t L = strlen(h);
		if (L >= sizeof t)
			L = sizeof t - 1;
		for (size_t i = 0; i < L; i++)
			t[i] = (char)((h[i] >= 'A' && h[i] <= 'Z') ? h[i] + 32 : h[i]);
		t[L] = '\0';
		if (strlen(h) < sizeof t && (!strcmp(t, "sha512") || !strcmp(t, "on") || !strcmp(t, "1") ||
					     !strcmp(t, "yes")))
			c->caster_hashed_auth = true;
		else if (strlen(h) < sizeof t && (!strcmp(t, "off") || !strcmp(t, "clear") ||
						  !strcmp(t, "0") || !strcmp(t, "no")))
			c->caster_hashed_auth = false;
		else {
			fail(err, n, "CASTER_AUTH_HASH : valeur inconnue (sha512 ou off)");
			goto bad;
		}
	}
	c->sourcetable_header = var_or_rtkc("SOURCETABLE_HEADER", "/etc/rtkc/sourcetable.header",
					    "/etc/rtkc/sourcetable.header", &averti_etc);
	c->bind = var_or("HUB_BIND", "0.0.0.0:8080");
	c->tls_bind = sdup(var("HUB_TLS_BIND"));
	if (var("HUB_TLS_PORT") && *var("HUB_TLS_PORT"))
		TRY(get_u16("HUB_TLS_PORT", "0", &c->tls_port, err, n));
	c->tls_dir = var_or("HUB_TLS_DIR", "/var/lib/hub/tls");
	{
		const char *s = var("HUB_TLS_SANS");
		s = s ? s : "127.0.0.1,10.88.0.1";
		size_t len = strlen(s), i = 0;
		while (i <= len) {
			size_t j = i;
			while (j < len && s[j] != ',')
				j++;
			size_t a = i, z = j;
			while (a < z && (s[a] == ' ' || s[a] == '\t'))
				a++;
			while (z > a && (s[z - 1] == ' ' || s[z - 1] == '\t'))
				z--;
			if (z > a) {
				TRY(mh_strlist_push(&c->tls_sans, s + a, z - a));
				if (mh_tls_nom_dns(c->tls_sans.v[c->tls_sans.n - 1]))
					TRY(mh_strlist_push(&c->allowed_hosts, s + a, z - a));
			}
			i = j + 1;
		}
	}
	c->station_plain_http = var_or("HUB_STATION_HTTP", "loopback");
	c->tls_admin = var_or("HUB_TLS_ADMIN", "open");
	{
		const char *t = var("HOST_AGENT_TOKEN");
		c->host_agent_token = sdup(t);
	}
	TRY(list("HUB_ALLOWED_ORIGINS", &c->allowed_origins));
	c->mfa_policy = var_or("HUB_MFA", "optional");
	for (char *p = c->mfa_policy; *p; p++)
		if (*p >= 'A' && *p <= 'Z')
			*p = (char)(*p + 32);
	c->admin_password = sdup(var("ADMIN_PASSWORD"));
	/* Propre au hub C (audit de conservation, D5) : fichier privé du mot de passe généré au
	 * premier démarrage. Par défaut dans le dossier des clés du hub (HUB_TLS_DIR). */
	if (var("HUB_ADMIN_PASSWORD_FILE")) {
		if (var("HUB_ADMIN_PASSWORD_FILE")[0] != '/') {
			fail(err, n, "HUB_ADMIN_PASSWORD_FILE : chemin absolu attendu");
			goto bad;
		}
		c->admin_password_file = strdup(var("HUB_ADMIN_PASSWORD_FILE"));
	} else if (c->tls_dir) {
		static const char nom[] = "/admin-premier-mot-de-passe";
		size_t dl = strlen(c->tls_dir);
		c->admin_password_file = malloc(dl + sizeof nom);
		if (c->admin_password_file) {
			memcpy(c->admin_password_file, c->tls_dir, dl);
			memcpy(c->admin_password_file + dl, nom, sizeof nom);
		}
	}
	if (!c->admin_password_file)
		goto bad;
	c->upstream_host = var_or("UPSTREAM_HOST", "");
	TRY(get_u16("UPSTREAM_PORT", "2101", &c->upstream_port, err, n));
	c->bench_name = sdup(var("BENCH_NAME"));
	TRY(list("BENCH_MOUNTS_DECLARED", &c->bench_mounts_declared));
	TRY(list("BENCH_MOUNTS_HIDDEN", &c->bench_mounts_hidden));
	c->webhook_url = sdup(var("ALERT_WEBHOOK_URL"));
	c->telegram_token = sdup(var("TELEGRAM_BOT_TOKEN"));
	if (var("ANTHROPIC_API_KEY")) {
		c->anthropic_api_key = sdup(var("ANTHROPIC_API_KEY"));
	} else if (var("ANTHROPIC_API_KEY_FILE")) {
		FILE *f = fopen(var("ANTHROPIC_API_KEY_FILE"), "r");
		if (f) {
			char k[4096];
			size_t r = fread(k, 1, sizeof k - 1, f);
			fclose(f);
			k[r] = '\0';
			char *a = k, *z = k + r;
			while (*a && (*a == ' ' || *a == '\t' || *a == '\n' || *a == '\r'))
				a++;
			while (z > a && (z[-1] == ' ' || z[-1] == '\t' || z[-1] == '\n' || z[-1] == '\r'))
				z--;
			*z = '\0';
			if (*a)
				c->anthropic_api_key = strdup(a);
			mh_wipe(k, sizeof k);
		}
	}
	c->anthropic_api_url = var_or("ANTHROPIC_API_URL", "https://api.anthropic.com");
	TRY(get_f64("AI_PRICE_IN_EUR_PER_MTOK", "3", &c->ai_price_in_eur_per_mtok, err, n));
	TRY(get_f64("AI_PRICE_OUT_EUR_PER_MTOK", "15", &c->ai_price_out_eur_per_mtok, err, n));
	c->ai_prix_poses = var("AI_PRICE_IN_EUR_PER_MTOK") && var("AI_PRICE_OUT_EUR_PER_MTOK");
	c->smtp_url = sdup(var("SMTP_URL"));
	c->smtp_from = sdup(var("SMTP_FROM"));
	c->telegram_chat_id = sdup(var("TELEGRAM_CHAT_ID"));
	TRY(get_i64("RETENTION_DAYS", "30", &c->retention_days, err, n));
	TRY(get_i64("ALERT_SILENT_AFTER_S", "60", &c->silent_after_s, err, n));
	c->archive_dir = var_or("HUB_ARCHIVE_DIR", "/var/lib/hub/archive");
	TRY(get_i64("HUB_ARCHIVE_DAYS", "0", &c->archive_days, err, n));
	TRY(get_f64("HUB_STATION_QUOTA_PER_MIN", "30", &c->station_quota_per_min, err, n));
	TRY(get_f64("ALERT_LATENCY_MS", "2000", &c->latency_warn_ms, err, n));
	TRY(get_f64("ALERT_POSITION_M", "0.05", &c->position_warn_m, err, n));
	c->public_url = sdup(var("HUB_PUBLIC_URL"));
	c->totp_issuer = var_or("HUB_TOTP_ISSUER", MH_TOTP_ISSUER_DEFAUT);
	if (c->totp_issuer && !mh_totp_issuer_valide(c->totp_issuer, strlen(c->totp_issuer))) {
		fail(err, n, "HUB_TOTP_ISSUER : 1 à %d octets UTF-8, sans « : », sans caractère de contrôle "
			     "ni blanc au début ou à la fin", MH_TOTP_ISSUER_MAX);
		goto bad;
	}
	c->source_url = var_or("HUB_SOURCE_URL", MH_SOURCE_URL_DEFAUT);
	if (c->source_url) {
		struct mh_maj_adresse a;
		enum mh_maj_adr_code code = mh_maj_adresse_analyser(c->source_url, strlen(c->source_url),
								    MH_MAJ_ADR_RESEAU_PRIVE, &a);
		if (code != MH_MAJ_ADR_OK) {
			fail(err, n, "HUB_SOURCE_URL : %s", mh_maj_adresse_raison(code));
			goto bad;
		}
	}
	c->public_caster_host = sdup(var("HUB_PUBLIC_CASTER_HOST"));
	c->operator_name = sdup(var("HUB_OPERATOR_NAME"));
	c->operator_contact = sdup(var("HUB_OPERATOR_CONTACT"));
	if (var("HUB_PUBLIC_CASTER_PORT")) {
		TRY(get_u16("HUB_PUBLIC_CASTER_PORT", "0", &c->public_caster_port, err, n));
		c->has_public_caster_port = true;
	}
	c->decipede_dir = var_or("HUB_DECIPEDE_DIR", "/var/lib/hub/decipede");
	c->decipede_url = sdup(var("HUB_DECIPEDE_URL"));
	{
		int dc = mh_on_off(var("HUB_DECIPEDE") ? var("HUB_DECIPEDE") : "off");
		if (dc < 0) {
			fail(err, n, "HUB_DECIPEDE : valeur inconnue (on ou off)");
			goto bad;
		}
		c->decipede_creation = dc;
	}
	c->updates_dir = var_or("HUB_UPDATES_DIR", "/var/lib/hub/updates");
	{
		int rf = mh_on_off(var("HUB_RECEIVER_FIRMWARE") ? var("HUB_RECEIVER_FIRMWARE") : "off");
		if (rf < 0) {
			fail(err, n, "HUB_RECEIVER_FIRMWARE : valeur inconnue (on ou off)");
			goto bad;
		}
		c->receiver_firmware = rf;
	}
	c->blocklist_base = var_or_rtkc("BLOCKLIST_BASE", "/etc/rtkc/blocklist", "/etc/rtkc/blocklist", &averti_etc);
	TRY(get_f64("ROVER_MAX_DISTANCE_KM", "50", &c->rover_max_distance_km, err, n));
	{
		const char *v = var("ROVER_MAX_SESSIONS_PER_IP");
		/* usize (64 bits) */
		const char *e = parse_u64_rust_err(v ? v : "10", UINT64_MAX, false, &c->rover_max_sessions_per_ip);
		if (e) {
			fail(err, n, "%s", e);
			goto bad;
		}
	}
	TRY(get_i64("ROVER_MAX_RECONNECTS_10MIN", "30", &c->rover_max_reconnects, err, n));
	{
		const char *v = var("VBS_ENABLE");
		c->vbs_enabled = v && !strcmp(v, "1");
		v = var("VBS_ADMIN");
		/* Ouvert d'origine : seul VBS_ADMIN=0 ferme les neuf opérations. */
		c->vbs_admin = !(v && !strcmp(v, "0"));
	}
	c->vbs_mountpoint = var_or("VBS_MOUNTPOINT", "VBS");
	c->vbs_config_dir = var_or("VBS_CONFIG_DIR", "/etc/vbs");
	c->vbsd_bin = sdup(var("VBSD_BIN"));
	{
		/* Sans VBS_ETAT_DIR, l'état est à côté du programme. */
		const char *v = var("VBS_ETAT_DIR");
		size_t l = v ? strlen(v) + sizeof "/etat" : 0;
		c->vbsd_etat = v ? malloc(l) : sdup(c->vbsd_bin);
		if (v && c->vbsd_etat)
			snprintf(c->vbsd_etat, l, "%s/etat", v);
	}
	c->vbs_frame = var_or("VBS_FRAME", "ETRF2000");
	TRY(get_i64("VBS_LIVE_AFTER_S", "180", &c->vbs_live_after_s, err, n));
	TRY(get_f64("VBS_COVERAGE_STEP_KM", "9", &c->vbs_coverage_step_km, err, n));
	TRY(get_f64("VBS_COVERAGE_MARGIN_KM", "70", &c->vbs_coverage_margin_km, err, n));
	c->vbs_tiles = var_or("VBS_TILES", "hex");
	/* Propre au hub C (vbs_couverture.h) : âge d'un calcul de couverture périmé, en heures. */
	TRY(get_f64("VBS_COVERAGE_STALE_H", "12", &c->vbs_coverage_stale_h, err, n));
	if (!(c->vbs_coverage_stale_h > 0.0 && c->vbs_coverage_stale_h <= 8760.0)) {
		fail(err, n, "VBS_COVERAGE_STALE_H : plus de 0 et 8760 heures au plus");
		goto bad;
	}
	/* Portée de la carte de couverture (km) : au-delà de toute base active, hors couverture. */
	TRY(get_f64("VBS_COVERAGE_MAX_KM", "28", &c->vbs_coverage_max_km, err, n));
	if (!(c->vbs_coverage_max_km > 0.0 && c->vbs_coverage_max_km <= 500.0)) {
		fail(err, n, "VBS_COVERAGE_MAX_KM : plus de 0 et 500 km au plus");
		goto bad;
	}
	c->vrs_set_aside_file = sdup(var("VRS_BASES_ECARTEES"));
	/* Réglages propres au hub C. */
	{
		uint64_t w = 8, p = 12;
		if (var("MH_WORKERS") && (!parse_u64_rust(var("MH_WORKERS"), 256, &w) || w == 0)) {
			fail(err, n, "MH_WORKERS : 1 à 256");
			goto bad;
		}
		if (var("MH_DB_POOL") && (!parse_u64_rust(var("MH_DB_POOL"), 256, &p) || p == 0)) {
			fail(err, n, "MH_DB_POOL : 1 à 256");
			goto bad;
		}
		uint64_t part = 128, delai = 60;
		if (var("HUB_MAX_CONNECTIONS_PER_IP") &&
		    !parse_u64_rust(var("HUB_MAX_CONNECTIONS_PER_IP"), 4096, &part)) {
			fail(err, n, "HUB_MAX_CONNECTIONS_PER_IP : 0 (sans limite) à 4096");
			goto bad;
		}
		if (var("HUB_REQUEST_TIMEOUT_S") &&
		    (!parse_u64_rust(var("HUB_REQUEST_TIMEOUT_S"), 3600, &delai) || delai < 5)) {
			fail(err, n, "HUB_REQUEST_TIMEOUT_S : 5 à 3600 secondes");
			goto bad;
		}
		c->max_connections_per_ip = (unsigned)part;
		c->request_timeout_s = (unsigned)delai;
		c->workers = (unsigned)w;
		c->db_pool = (unsigned)p;
	}
	c->migrations_dir = var_or_rtkc("MH_MIGRATIONS_DIR", "/usr/share/rtkc-hub/migrations",
					 "/usr/share/rtkc-hub/migrations", &averti_share);
	c->static_dir = var_or_rtkc("MH_STATIC_DIR", "/usr/share/rtkc-hub/static", "/usr/share/rtkc-hub/static",
				     &averti_share);
	c->charte_css = var_or_rtkc("MH_CHARTE_CSS", "/usr/share/rtkc-hub/charte.css", "/usr/share/rtkc-hub/charte.css",
				      &averti_share);
	c->manuel_dir = var_or_rtkc("MH_MANUEL_DIR", "/usr/share/rtkc-hub/manuel", "/usr/share/rtkc-hub/manuel",
				     &averti_share);
	if (var("MH_MAINTENANCE_DIR")) {
		if (var("MH_MAINTENANCE_DIR")[0] != '/') {
			fail(err, n, "MH_MAINTENANCE_DIR : chemin absolu attendu");
			goto bad;
		}
		c->maintenance_dir = strdup(var("MH_MAINTENANCE_DIR"));
		if (!c->maintenance_dir)
			goto bad;
	}
	/* Seuils de la surveillance des positions (position_calculee.h) ; absent : rien n'est éprouvé. */
	if (var("MH_SEUILS_SURVEILLANCE")) {
		if (var("MH_SEUILS_SURVEILLANCE")[0] != '/') {
			fail(err, n, "MH_SEUILS_SURVEILLANCE : chemin absolu attendu");
			goto bad;
		}
		c->seuils_surveillance = strdup(var("MH_SEUILS_SURVEILLANCE"));
		if (!c->seuils_surveillance)
			goto bad;
	}
	if (var("MH_BASCULE_DIR")) {
		if (var("MH_BASCULE_DIR")[0] != '/') {
			fail(err, n, "MH_BASCULE_DIR : chemin absolu attendu");
			goto bad;
		}
		c->bascule_dir = strdup(var("MH_BASCULE_DIR"));
		if (!c->bascule_dir)
			goto bad;
	}
	if (var("MH_SECOURS_CASTER_ETAT")) {
		if (var("MH_SECOURS_CASTER_ETAT")[0] != '/') {
			fail(err, n, "MH_SECOURS_CASTER_ETAT : chemin absolu attendu");
			goto bad;
		}
		c->secours_caster_etat = strdup(var("MH_SECOURS_CASTER_ETAT"));
		if (!c->secours_caster_etat)
			goto bad;
	}
	if (var("MH_SRTM_DIR")) {
		const char *d = var("MH_SRTM_DIR");
		if (d[0] != '/' || strlen(d) >= 480) {
			fail(err, n, "MH_SRTM_DIR : chemin absolu de moins de 480 caractères attendu");
			goto bad;
		}
		c->srtm_dir = strdup(d);
		if (!c->srtm_dir)
			goto bad;
	}
	if (var("MH_ALTI_DIR")) {
		const char *d = var("MH_ALTI_DIR");
		if (d[0] != '/' || strlen(d) >= 240) {
			fail(err, n, "MH_ALTI_DIR : chemin absolu de moins de 240 caractères attendu");
			goto bad;
		}
		c->alti_dir = strdup(d);
		if (!c->alti_dir)
			goto bad;
	}
	/* Mode de la politique de sécurité de contenu (src/csp.h). Une valeur inconnue arrête le
	 * démarrage : le hub ne devine pas un réglage de sécurité. */
	const char *csp = var("MH_CSP_MODE");
	if (csp && !strcmp(csp, "bloquant")) {
		c->csp_bloquant = true;
	} else if (csp && strcmp(csp, "rapport") != 0) {
		fail(err, n, "MH_CSP_MODE : « rapport » (défaut) ou « bloquant » attendu");
		goto bad;
	}
	return 0;
bad:
	if (!err[0])
		fail(err, n, "configuration illisible (mémoire)");
	mh_config_free(c);
	return -1;
}

static void wipe_free(char *s)
{
	if (s) {
		mh_wipe(s, strlen(s));
		free(s);
	}
}

bool mh_totp_issuer_valide(const char *s, size_t n)
{
	if (!s || n == 0 || n > MH_TOTP_ISSUER_MAX || s[0] == ' ' || s[n - 1] == ' ')
		return false;
	const unsigned char *p = (const unsigned char *)s;
	size_t i = 0;
	while (i < n) {
		unsigned char c = p[i];
		uint32_t cp;
		size_t k;
		if (c < 0x80) {
			cp = c;
			k = 1;
		} else if (c >= 0xC2 && c <= 0xDF) {
			cp = c & 0x1Fu;
			k = 2;
		} else if (c >= 0xE0 && c <= 0xEF) {
			cp = c & 0x0Fu;
			k = 3;
		} else if (c >= 0xF0 && c <= 0xF4) {
			cp = c & 0x07u;
			k = 4;
		} else
			return false;
		if (k > n - i)
			return false;
		for (size_t j = 1; j < k; j++) {
			if ((p[i + j] & 0xC0u) != 0x80u)
				return false;
			cp = (cp << 6) | (p[i + j] & 0x3Fu);
		}
		if ((k == 3 && cp < 0x800) || (k == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
		    (cp >= 0xD800 && cp <= 0xDFFF))
			return false;
		if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0x2028 || cp == 0x2029 || cp == ':')
			return false;
		i += k;
	}
	return true;
}

void mh_config_free(mh_config *c)
{
	char **plain[] = {&c->database_url, &c->caster_host, &c->mapi_user, &c->caster_config_dir,
			  &c->sourcetable_header, &c->bind, &c->tls_bind, &c->tls_dir,
			  &c->station_plain_http, &c->tls_admin, &c->mfa_policy,
			  &c->upstream_host, &c->bench_name, &c->webhook_url, &c->telegram_chat_id,
			  &c->anthropic_api_url, &c->smtp_from, &c->archive_dir, &c->public_url, &c->totp_issuer,
			  &c->source_url,
			  &c->public_caster_host, &c->operator_name, &c->operator_contact, &c->decipede_dir,
			  &c->decipede_url, &c->updates_dir,
			  &c->blocklist_base, &c->vbs_mountpoint, &c->vbs_config_dir, &c->vbsd_bin, &c->vbsd_etat,
			  &c->vbs_frame, &c->vbs_tiles, &c->vrs_set_aside_file, &c->migrations_dir,
			  &c->static_dir, &c->charte_css, &c->manuel_dir, &c->maintenance_dir,
			  &c->bascule_dir, &c->seuils_surveillance, &c->secours_caster_etat, &c->srtm_dir, &c->alti_dir, &c->admin_password_file};
	for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++) {
		free(*plain[i]);
		*plain[i] = nullptr;
	}
	char **secret[] = {&c->mapi_password, &c->ntrip_service_password, &c->jwt_secret, &c->host_agent_token,
			   &c->admin_password, &c->telegram_token, &c->anthropic_api_key,
			   &c->smtp_url};
	for (size_t i = 0; i < sizeof secret / sizeof secret[0]; i++) {
		wipe_free(*secret[i]);
		*secret[i] = nullptr;
	}
	mh_strlist_free(&c->tls_sans);
	mh_strlist_free(&c->allowed_hosts);
	mh_strlist_free(&c->allowed_origins);
	mh_strlist_free(&c->bench_mounts_declared);
	mh_strlist_free(&c->bench_mounts_hidden);
	mh_netlist_free(&c->admin_allow);
	mh_netlist_free(&c->admin_deny);
	mh_netlist_free(&c->trusted_proxies);
	mh_netlist_free(&c->passerelles);
}
