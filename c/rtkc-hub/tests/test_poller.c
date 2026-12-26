/*
 * Essais des fonctions pures des tâches de fond (poller.c) et des lectures des réponses du
 * caster (mapi.c) : dates RFC 3339 de chrono, horodatages de PostgreSQL, genre des sessions,
 * lignes STR, /net, /sourcetables, /rtcm, ECEF → latitude, longitude, hauteur. Les valeurs
 * attendues viennent du Rust (essais de crates/hub, banc « collecte »).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mapi.h"
#include "notify.h"
#include "journal.h"
#include "poller.h"
#include "prive.h"
#include "comptes.h"
#include "rover_gw.h"
#include "vbs.h"
#include "watch.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

/* vrai si la date se lit et vaut `ns` nanosecondes depuis 1970 */
static bool rf(const char *s, size_t n, long long ns)
{
	mh_instant t;
	return mh_rfc3339(s, n, &t) == 0 && t.s * 1000000000 + t.ns == ns;
}

static int ok(const char *s, size_t n)
{
	mh_instant t;
	return mh_rfc3339(s, n, &t) == 0;
}

static void dates(void)
{
	CHECK(rf("2026-10-31T09:00:00.000000Z", 27, 1793437200000000000LL));
	CHECK(rf("1970-01-01T00:00:00Z", 20, 0LL));
	CHECK(rf("1970-01-01 01:00:00+01:00", 25, 0LL));
	CHECK(rf("1970-01-01t00:00:00.123456789123z", 33, 123456789LL));
	/* horodate (time) : une seconde intercalaire est lue 59,999999999, fraction ignorée */
	CHECK(rf("1970-01-01T00:00:60Z", 20, 59999999999LL));
	CHECK(rf("1970-01-01T00:00:60.5Z", 22, 59999999999LL));
	CHECK(ok("1970-01-01T00:00:61Z", 20) != 1);
	CHECK(rf("1970-01-01T00:00:00\xe2\x88\x92" "01:30", 27, 5400000000000LL));
	CHECK(ok("1970-01-01T00:00:00+24:00", 25) != 1);
	CHECK(ok("1970-01-01T00:00:00+01:60", 25) != 1);
	CHECK(ok("1970-01-01T00:00:00+0100", 24) != 1);
	CHECK(ok("1970-01-01T00:00:00.Z", 21) != 1);
	CHECK(ok("2026-02-29T00:00:00Z", 20) != 1);
	CHECK(ok("2024-02-29T00:00:00Z", 20) == 1);
	CHECK(ok("2026-10-31T24:00:00Z", 20) != 1);
	CHECK(ok("2026-10-31T09:00:00Z ", 21) != 1);
	mh_instant t = {253402300799LL, 999999999}; /* 9999-12-31T23:59:59.999999999Z */
	CHECK(mh_instant_us(t) == 253402300799999999LL);
	CHECK(mh_instant_us((mh_instant){946684799, 999999500}) == 946684800000000LL);
	CHECK(mh_instant_us((mh_instant){946684800, 999}) == 946684800000000LL);
	CHECK(mh_instant_us((mh_instant){946684799, 1000999}) == 946684799001001LL); /* chrono : vers zéro */
	int64_t us;
	CHECK(mh_pg_ts_us("1970-01-01 00:00:01.5+00", &us) == 0 && us == 1500000);
	CHECK(mh_pg_ts_us("2026-10-31 09:00:00+00", &us) == 0 && us == 1793437200000000);
	CHECK(mh_pg_ts_us("pas une date", &us) != 0);
}

static void genres(void)
{
	const char *service = mh_session_kind("client", 6, nullptr, 0, false, "A", 1, true, "hub-services", 12);
	CHECK(service && !strcmp(service, "hub"));
	const char *moteur = mh_session_kind("client", 6, "NTRIP vbs-engine/1", 18, true, "STN", 3, true, "hub-services", 12);
	CHECK(moteur && !strcmp(moteur, "vbsd"));
	CHECK(!mh_session_kind("client", 6, nullptr, 0, false, "A", 1, true, "rover", 5));
	CHECK(!mh_session_kind("client", 6, nullptr, 0, false, "A", 1, true, nullptr, 0));
	CHECK(!mh_session_kind("source", 6, nullptr, 0, false, "A", 1, true, "hub-services", 12));
	CHECK(mh_session_kind("client", 6, "NTRIP RtkcHub-internal/1", 29, true, "NEAR", 4, true, nullptr, 0) &&
	      !strcmp(mh_session_kind("client", 6, "NTRIP RtkcHub-internal/1", 29, true, "NEAR", 4, true, nullptr, 0), "hub"));
	CHECK(!mh_session_kind("source", 6, "NTRIP RtkcHub-internal/1", 29, true, "EPH", 3, true, nullptr, 0));
	CHECK(!strcmp(mh_session_kind("client", 6, "NTRIP vbs-engine/1", 18, true, "STN", 3, true, nullptr, 0), "vbsd"));
	CHECK(!strcmp(mh_session_kind("source_fetcher", 14, nullptr, 0, false, "45.1/4.2/200?c=7", 16, true, nullptr, 0),
		      "vbs_upstream"));
	CHECK(!mh_session_kind("source_fetcher", 14, nullptr, 0, false, "STN", 3, true, nullptr, 0));
	CHECK(!mh_session_kind("client", 6, "NTRIP u-blox", 12, true, "NEAR", 4, true, nullptr, 0));
}

static void lignes_str(void)
{
	mh_buf i, n, c;
	mh_buf_init(&i, 0);
	mh_buf_init(&n, 0);
	mh_buf_init(&c, 0);
	const char *l = " STR;CT01;Ferme  test;RTCM 3.3;;2;GPS;NET;FRA;43.95;4.81;0 ";
	mh_str_fields(l, strlen(l), &i, &n, &c);
	CHECK(i.len == 11 && !memcmp(i.data, "Ferme  test", 11) && n.len == 3 && c.len == 3);
	mh_buf_reset(&i);
	mh_buf_reset(&n);
	mh_buf_reset(&c);
	mh_str_fields("STR;A;b", 7, &i, &n, &c);
	CHECK(i.len == 0 && n.len == 0 && c.len == 0);
	mh_buf_free(&i);
	mh_buf_free(&n);
	mh_buf_free(&c);
}

static void reponses_caster(void)
{
	/* essai lecture_net_amont_et_fork de mapi.rs */
	const char *j = "{\"12\":{\"ip\":\"10.0.0.2\",\"port\":50000,\"id\":12,\"received_bytes\":1200,\"sent_bytes\":30,"
			"\"type\":\"source\",\"wildcard\":false,\"mountpoint\":\"STN\",\"start\":\"2026-10-31T09:00:00.000000Z\","
			"\"tcp_info\":{\"rtt\":1500,\"rttvar\":3}},"
			"\"13\":{\"id\":13,\"received_bytes\":80,\"sent_bytes\":90000,\"type\":\"client\",\"wildcard\":false,"
			"\"mountpoint\":\"NEAR\",\"position\":{\"lat\":43.9,\"lon\":4.8},\"source_virtual\":true,"
			"\"virtual_mountpoint\":\"STN\",\"distance_km\":1.2,"
			"\"gga\":{\"count\":3,\"bad_count\":0,\"date\":\"2026-10-31T11:16:24.141Z\",\"utc\":\"111624.00\","
			"\"quality\":4,\"nsats\":12,\"hdop\":1.0,\"alt\":100.0}}}";
	mh_cnet net;
	CHECK(mh_cnet_parse(j, strlen(j), &net) == 0 && net.n == 2);
	if (net.n == 2) {
		CHECK(net.v[0].id == 12 && net.v[0].has_rtt && net.v[0].rtt == 1500 && !net.v[0].has_gga);
		CHECK(net.v[1].has_gga && net.v[1].gga_count == 3 && net.v[1].has_quality && net.v[1].quality == 4 &&
		      !net.v[1].has_diff_age && !net.v[1].has_vbs);
		CHECK(mh_ostr_eq(net.v[1].virtual_mountpoint, "STN", 3));
	}
	mh_cnet_free(&net);
	CHECK(mh_cnet_parse("{}", 2, &net) == 0 && net.n == 0);
	mh_cnet_free(&net);
	const char *bad[] = {"null", "[]", "{\"1\":{\"type\":\"x\"}}", "{\"1\":{\"id\":1.5,\"type\":\"x\"}}",
			     "{\"1\":{\"id\":1,\"type\":\"x\",\"port\":2147483648}}",
			     "{\"1\":{\"id\":1,\"type\":\"x\",\"received_bytes\":null}}",
			     "{\"1\":{\"id\":1,\"type\":\"x\",\"position\":{\"lat\":1}}}",
			     "{\"1\":{\"id\":1,\"type\":\"x\",\"tcp_info\":[]}}"};
	for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) {
		CHECK(mh_cnet_parse(bad[k], strlen(bad[k]), &net) != 0);
		mh_cnet_free(&net);
	}
	const char *t = "{\"b\":{\"host\":\"h2\",\"port\":1,\"mountpoints\":{\"Z\":{\"str\":\"s\",\"lat\":1,\"lon\":2},"
			"\"A\":{\"str\":\"t\",\"lat\":3.5,\"lon\":4,\"virtual\":true}}},\"a\":{\"host\":\"h1\",\"port\":2},"
			"\"c\":{\"host\":\"h3\"}}";
	mh_sourcetables st;
	CHECK(mh_sourcetables_parse(t, strlen(t), &st) == 0 && st.n == 2);
	if (st.n == 2)
		CHECK(mh_ostr_eq(st.v[0].name, "A", 1) && st.v[0].is_virtual && st.v[0].lat == 3.5 &&
		      mh_ostr_eq(st.v[1].host, "h2", 2));
	mh_sourcetables_free(&st);
	mh_rtcm rt;
	CHECK(mh_rtcm_parse(" null\n", 6, &rt) == 0 && rt.n == 0);
	mh_rtcm_free(&rt);
	const char *r = "{\"A\":{\"pos\":{\"x\":1,\"y\":-2,\"z\":3},\"msg_counts\":{\"1005\":2}},\"B\":{\"types\":\"1077\"}}";
	CHECK(mh_rtcm_parse(r, strlen(r), &rt) == 0 && rt.n == 1 && rt.v[0].y == -2);
	mh_rtcm_free(&rt);
	CHECK(mh_rtcm_parse("{\"A\":{\"msg_counts\":{\"1005\":2.5}}}", 33, &rt) != 0);
	mh_rtcm_free(&rt);
}

static void geodesie(void)
{
	double lat, lon, h;
	mh_ecef_to_llh(4201575.4, 189148.2, 4779061.8, &lat, &lon, &h);
	/* même libm que le Rust (glibc) : valeurs exactes (calculées par le même algorithme) */
	CHECK(lat == 48.84126780549563 && lon == 2.5776239141696444 && h == 136.08477879874408);
}

/* alerts.rs : essais un_canal_servi_n_est_pas_rejoue, un_proprietaire_en_echec_attend_sans_bloquer_les_autres */
static void notifications(void)
{
	mh_deliv_reset();
	CHECK(mh_deliv_pending(true, 7, false, MH_CH_WEBHOOK) && mh_deliv_pending(true, 7, false, MH_CH_TELEGRAM));
	mh_deliv_sent(true, 7, false, MH_CH_TELEGRAM);
	CHECK(mh_deliv_pending(true, 7, false, MH_CH_WEBHOOK));
	CHECK(!mh_deliv_pending(true, 7, false, MH_CH_TELEGRAM));
	CHECK(mh_deliv_pending(true, 7, true, MH_CH_TELEGRAM));
	CHECK(mh_deliv_pending(false, 7, false, MH_CH_TELEGRAM));
	mh_deliv_sent(true, 7, false, MH_CH_MAIL);
	mh_deliv_forget(true, 7, false, MH_CH_MAIL);
	CHECK(!mh_deliv_pending(true, 7, false, MH_CH_TELEGRAM) && mh_deliv_pending(true, 7, false, MH_CH_MAIL));
	mh_deliv_forget(true, 7, false, MH_CH_TELEGRAM);
	CHECK(mh_deliv_pending(true, 7, false, MH_CH_TELEGRAM));
	int64_t w[8], t0 = 1000000;
	CHECK(mh_deliv_waiting(t0, MH_CH_WEBHOOK, w, 8) == 0);
	mh_deliv_failed(3, MH_CH_WEBHOOK, t0);
	CHECK(mh_deliv_waiting(t0 + 5000, MH_CH_WEBHOOK, w, 8) == 1 && w[0] == 3);
	/* hub C : l'attente ne vaut que pour le canal en échec */
	CHECK(mh_deliv_waiting(t0 + 5000, MH_CH_TELEGRAM, w, 8) == 0);
	CHECK(mh_deliv_waiting(t0 + 11000, MH_CH_WEBHOOK, w, 8) == 0);
	for (int i = 0; i < 20; i++)
		mh_deliv_failed(3, MH_CH_WEBHOOK, t0);
	CHECK(mh_deliv_waiting(t0 + 599000, MH_CH_WEBHOOK, w, 8) == 1);
	CHECK(mh_deliv_waiting(t0 + 601000, MH_CH_WEBHOOK, w, 8) == 0);
	mh_deliv_delivered(3, MH_CH_WEBHOOK);
	CHECK(mh_deliv_waiting(t0, MH_CH_WEBHOOK, w, 8) == 0);
	/* hub C : alertes refusées, la plus anciennement refusée d'abord, oubliées après 10 min */
	mh_deliv_refused(false, 11, MH_CH_WEBHOOK, t0);
	mh_deliv_refused(false, 12, MH_CH_WEBHOOK, t0 + 1);
	mh_deliv_refused(false, 11, MH_CH_WEBHOOK, t0 + 2);
	mh_deliv_refused(true, 13, MH_CH_WEBHOOK, t0 + 2);
	CHECK(mh_deliv_refusals(t0 + 3, false, MH_CH_WEBHOOK, w, 8) == 2 && w[0] == 12 && w[1] == 11);
	CHECK(mh_deliv_refusals(t0 + 3, false, MH_CH_TELEGRAM, w, 8) == 0);
	mh_deliv_accepted(false, 12, MH_CH_WEBHOOK);
	CHECK(mh_deliv_refusals(t0 + 3, false, MH_CH_WEBHOOK, w, 8) == 1 && w[0] == 11);
	CHECK(mh_deliv_refusals(t0 + 2 + MH_DELIV_REFUS_MS, false, MH_CH_WEBHOOK, w, 8) == 0);
	for (int64_t i = 0; i < MH_DELIV_REFUS_MAX + 5; i++)
		mh_deliv_refused(false, i, MH_CH_TELEGRAM, t0);
	CHECK(mh_deliv_refusals(t0, false, MH_CH_TELEGRAM, w, 8) == 8 && w[0] == 5);
	mh_deliv_reset();
	/* db::retention_interval_days */
	int32_t d = 0;
	CHECK(mh_retention_interval_days(30, 1, &d) && d == 30);
	CHECK(mh_retention_interval_days(30, 4, &d) && d == 120);
	CHECK(!mh_retention_interval_days(0, 1, &d) && !mh_retention_interval_days(-5, 4, &d));
	CHECK(mh_retention_interval_days(999999999, 4, &d) && d == 36500);
	CHECK(mh_retention_interval_days(INT64_MAX, 4, &d) && d == 36500);
	/* format!("{:+.3}") de Rust */
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_rs_fixed(&b, -0.0, 3, true);
	mh_rs_fixed(&b, 0.0005, 3, false);
	mh_rs_fixed(&b, INFINITY, 1, true);
	mh_buf_putc(&b, 0);
	CHECK(!mh_buf_failed(&b) && !strcmp(b.data, "-0.0000.001+inf"));
	mh_buf_free(&b);
}

/* Passerelle WebSocket des rovers : tickets à usage unique, noms NTRIP des sessions d'appareil,
 * table recopiée pour mh-poller (gateway_device_of), appareils révoqués (rover_gw.c). */
static void passerelle(void)
{
	char dir[] = "/tmp/test-passerelle-XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);
	setenv("MH_RUN_DIR", dir, 1);
	mh_config cfg;
	memset(&cfg, 0, sizeof cfg);
	mh_gw_init(&cfg);
	char t[33], dev[13];
	CHECK(mh_gw_issue_ticket(nullptr, t) && strlen(t) == 32);
	CHECK(mh_gw_consume_ticket(t, 32, dev) && dev[0] == 0);
	CHECK(!mh_gw_consume_ticket(t, 32, dev));
	CHECK(!mh_gw_consume_ticket("inconnu", 7, dev));
	CHECK(mh_gw_issue_ticket("DEV123456789", t));
	CHECK(mh_gw_consume_ticket(t, 32, dev) && !strcmp(dev, "DEV123456789"));
	char u[28], h[65];
	CHECK(mh_gw_user_for("DEV123456789", u) && !strncmp(u, "ws-", 3) && strlen(u) == 27);
	mh_sha256_hex(u, strlen(u), h);
	mh_gw_table tb;
	CHECK(mh_gw_table_load(&cfg, &tb) == 0 && tb.n == 1);
	const char *d = mh_gw_table_device_of(&tb, h);
	CHECK(d && !strcmp(d, "DEV123456789"));
	CHECK(!mh_gw_table_device_of(&tb, "0000"));
	mh_gw_table_free(&tb);
	char(*hs)[65] = nullptr;
	size_t n = 0;
	CHECK(mh_gw_hashes("DEV123456789", &hs, &n) == 0 && n == 1 && !strcmp(hs[0], h));
	free(hs);
	CHECK(!mh_gw_device_revoked("DEV123456789"));
	mh_gw_forget_device("DEV123456789");
	CHECK(mh_gw_device_revoked("DEV123456789"));
	CHECK(mh_gw_table_load(&cfg, &tb) == 0 && tb.n == 0);
	mh_gw_table_free(&tb);
	CHECK(mh_gw_reserve_session());
	mh_gw_release_session();
	char p[128];
	mh_gw_file(&cfg, p, sizeof p);
	unlink(p);
	rmdir(dir);
	unsetenv("MH_RUN_DIR");
}

/* Dossier privé des fichiers d'échange (prive.c ; audit de décembre 2026, P-06 et P-08) : dossier
 * écrit par d'autres ou lien refusés, fichiers liens ou trop gros refusés, aller-retour. */
static void dossier_prive(void)
{
	char dir[] = "/tmp/test-prive-XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);
	setenv("MH_RUN_DIR", dir, 1);
	mh_config cfg;
	memset(&cfg, 0, sizeof cfg);
	char p[256], q[256];
	CHECK(mh_prive_chemin(&cfg, "f", p, sizeof p) == 0);
	CHECK(mh_prive_ecrire(p, "abc", 3) == 0);
	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_prive_lire(p, 16, &b) == 0 && b.len == 3 && !memcmp(b.data, "abc", 3));
	mh_buf_free(&b);
	CHECK(mh_prive_present(p));
	/* trop gros */
	mh_buf_init(&b, 0);
	CHECK(mh_prive_lire(p, 2, &b) == -1);
	mh_buf_free(&b);
	/* absent */
	CHECK(mh_prive_chemin(&cfg, "absent", q, sizeof q) == 0);
	mh_buf_init(&b, 0);
	CHECK(mh_prive_lire(q, 16, &b) == 1);
	mh_buf_free(&b);
	/* lien vers un fichier : ni lu ni pris pour un drapeau */
	CHECK(mh_prive_chemin(&cfg, "lien", q, sizeof q) == 0);
	CHECK(symlink(p, q) == 0);
	mh_buf_init(&b, 0);
	CHECK(mh_prive_lire(q, 16, &b) == -1);
	mh_buf_free(&b);
	CHECK(!mh_prive_present(q));
	/* écriture à travers un lien : le lien est remplacé, sa cible reste intacte */
	CHECK(mh_prive_ecrire(q, "xyz", 3) == 0);
	mh_buf_init(&b, 0);
	CHECK(mh_prive_lire(p, 16, &b) == 0 && b.len == 3 && !memcmp(b.data, "abc", 3));
	mh_buf_free(&b);
	unlink(q);
	/* dossier écrit par d'autres : refusé */
	CHECK(chmod(dir, 0777) == 0);
	CHECK(mh_prive_chemin(&cfg, "f", q, sizeof q) == -1);
	CHECK(chmod(dir, 0700) == 0);
	/* MH_RUN_DIR qui est un lien vers le dossier : refusé */
	char lien[300];
	snprintf(lien, sizeof lien, "%s-lien", dir);
	CHECK(symlink(dir, lien) == 0);
	setenv("MH_RUN_DIR", lien, 1);
	CHECK(mh_prive_chemin(&cfg, "f", q, sizeof q) == -1);
	unlink(lien);
	unlink(p);
	rmdir(dir);
	unsetenv("MH_RUN_DIR");
}

/* Essais de vbs.rs repris (generator_rtkbase_et_autres, grille_de_couverture), lecture de la
 * sortie de vbsd (exemple des commentaires de vbs.rs) et module d'un fichier C (journal). */
static bool gen(const char *g, const char *rec, const char *fw)
{
	mh_buf r, f;
	mh_buf_init(&r, 0);
	mh_buf_init(&f, 0);
	mh_vbs_receiver_from_generator(g, strlen(g), &r, &f);
	bool ok = r.len == strlen(rec) && (!r.len || !memcmp(r.data, rec, r.len)) && f.len == strlen(fw) &&
		  (!f.len || !memcmp(f.data, fw, f.len));
	mh_buf_free(&r);
	mh_buf_free(&f);
	return ok;
}

static void vbs(void)
{
	CHECK(gen("NTRIP RTKBase Unicore_UM980 2.6.3 R4.10Build11833", "UNICORE UM980", "R4.10Build11833"));
	CHECK(gen("NTRIP RTKBase septentrio_mosaic-X5 2.7.0 4.14.4", "SEPTENTRIO MOSAIC-X5", "4.14.4"));
	CHECK(gen("NTRIP RTKBase Unicore_UM982 2.6.3 ?", "UNICORE UM982", ""));
	CHECK(gen("NTRIP SEPT MOSAIC-X5 4.15.1", "SEPT MOSAIC-X5", "4.15.1"));
	CHECK(gen("NTRIP TRIMBLE NETR9 5.56,30/SEP/2", "TRIMBLE NETR9", "5.56,30/SEP/2"));
	CHECK(gen("NTRIP", "", ""));
	CHECK(gen("Ublox_ZED-F9P  ", "UBLOX ZED-F9P", ""));
	CHECK(!strcmp(mh_vbs_family("UNICORE UM982", 13), "UM980"));
	CHECK(!strcmp(mh_vbs_family("SEPT MOSAIC-X5", 14), "MOSAIC"));
	CHECK(!strcmp(mh_vbs_family("U-BLOX ZED-F9P", 14), "F9P"));
	CHECK(!strcmp(mh_vbs_family("TRIMBLE NETR9", 13), "OTHER"));
	double pts[4] = {45.0, 3.0, 45.5, 3.5}, *g = nullptr;
	size_t n = 0;
	CHECK(mh_vbs_coverage_grid(pts, 2, 9.0, 70.0, &g, &n) == 0 && n == 298);
	double la0 = 90, la1 = -90;
	for (size_t i = 0; i < n; i++) {
		la0 = g[2 * i] < la0 ? g[2 * i] : la0;
		la1 = g[2 * i] > la1 ? g[2 * i] : la1;
	}
	CHECK(la0 == 44.45144 && la1 == 46.07014);
	free(g);
	g = nullptr;
	double iles[] = {48.8566, 2.3522, 16.241, -61.534};
	CHECK(mh_vbs_coverage_grid(iles, 2, 9.0, 70.0, &g, &n) == 0 && n > 300 && n < 1500);
	bool proche = true;
	for (size_t i = 0; i < n; i++) {
		double lat = g[2 * i], lon = g[2 * i + 1];
		bool ok = false;
		for (size_t j = 0; j < 4; j += 2)
			if (111.2 * hypot(lat - iles[j], (lon - iles[j + 1]) * cos(lat * 0.017453292519943295)) <= 70)
				ok = true;
		proche = proche && ok;
	}
	CHECK(proche);
	free(g);
	g = nullptr;
	double seule[] = {45.123456, 3.987654, 45.123456, 3.987654};
	CHECK(mh_vbs_coverage_grid(seule, 1, 20, 5, &g, &n) == 0 && n == 1);
	CHECK(n == 1 && g && g[0] == 45.12346 && g[1] == 3.98765);
	free(g);
	g = nullptr;
	CHECK(mh_vbs_coverage_grid(seule, 2, 20, 5, &g, &n) == 0 && n == 1);
	free(g);
	g = nullptr;
	CHECK(mh_vbs_coverage_grid(pts, 0, 9.0, 70.0, &g, &n) == 0 && n == 0 && !g);
	const char *out = "tile H0123C0456 staid 1234 centre 46.01234 3.01234 h 250 m\n"
			  "  STN      ETRF2000   UNICORE UM980            backup (2 + 1)\n"
			  "cluster: master STN, 3 auxiliaries, longest baseline 41.2 km, inside hull\n"
			  "R2 SERVE: homogeneous UM980 cluster (nearest base 24.0 km)\n";
	mh_vbs_decision d;
	CHECK(mh_vbs_parse_decide(out, strlen(out), &d) == 0 && !strcmp(d.tile, "H0123C0456") && d.has_staid &&
	      d.staid == 1234 && d.has_h && d.h == 250 && d.served && !strcmp(d.rule, "R2") && d.has_nearest &&
	      d.nearest_km == 24.0 && d.has_naux && d.naux == 3 && d.inside_hull && json_array_size(d.bases) == 1);
	/* vbsd sans ligne « distances: » : champs à null, jamais une valeur inventée. */
	json_t *dj = mh_vbs_decision_json(&d);
	CHECK(dj && !d.has_distances && json_is_null(json_object_get(dj, "rover_base_km")) &&
	      json_is_null(json_object_get(dj, "rover_virtual_km")) && json_is_null(json_object_get(dj, "selected_family")));
	json_decref(dj);
	mh_vbs_decision_free(&d);
	/* vbsd qui donne la ligne « distances: » : lue telle quelle. */
	const char *out2 = "tile H0123C0456 staid 1234 centre 46.01234 3.01234 h 250 m\n"
			   "distances: 30.5 31.0 4.25 12.0 UM980\n"
			   "R2 SERVE: homogeneous UM980 cluster (nearest base 30.5 km)\n";
	CHECK(mh_vbs_parse_decide(out2, strlen(out2), &d) == 0 && d.has_distances && d.rover_base_km == 30.5 &&
	      d.rover_family_km == 31.0 && d.rover_virtual_km == 4.25 && d.cluster_radius_km == 12.0 &&
	      !strcmp(d.selected_family, "UM980"));
	dj = mh_vbs_decision_json(&d);
	CHECK(dj && json_real_value(json_object_get(dj, "rover_virtual_km")) == 4.25 &&
	      !strcmp(json_string_value(json_object_get(dj, "selected_family")), "UM980"));
	json_decref(dj);
	mh_vbs_decision_free(&d);
	char code[96];
	CHECK(mh_journal_code("src/vbs.c", code, sizeof code) && !strcmp(code, "rtkc_hub::vbs"));
	CHECK(mh_journal_code("src/routes_vbs.c", code, sizeof code) && !strcmp(code, "rtkc_hub::api::vbs"));
	CHECK(mh_journal_code("src/poller_main.c", code, sizeof code) && !strcmp(code, "rtkc_hub::poller"));
	CHECK(!mh_journal_code("src/watch_db.c", code, sizeof code) && !mh_journal_code("src/notify.c", code, sizeof code));
	/* relevé des points virtuels, propre au C : jamais dans error_reports */
	CHECK(!mh_journal_code("src/virtuels.c", code, sizeof code) && !strcmp(code, "rtkc_hub::virtuels"));
	CHECK(mh_journal_code("src/virtuel.c", code, sizeof code) && mh_journal_code("src/virtuels2.c", code, sizeof code));
}

int main(void)
{
	passerelle();
	dossier_prive();
	vbs();
	notifications();
	dates();
	genres();
	lignes_str();
	reponses_caster();
	geodesie();
	mh_gw_free_all();
	printf("test_poller : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
