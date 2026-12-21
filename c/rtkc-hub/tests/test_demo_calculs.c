/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * SSR, Ginan et PPP fictifs du mode démonstration (src/demo_calculs.c, propre au hub C). Vérifie, sans
 * base de données :
 *   - déterminisme : même heure, même document (au caractère près) ; l'heure qui avance change les
 *     âges, les compteurs et la convergence ;
 *   - le SSR fictif : forme de GET /api/v1/ssr (configuration, 6 sources dont « ginan » et un flux
 *     d'éphémérides, état du combiné, consommateurs, état de Ginan), chaque objet marqué « demo » ;
 *     historique des écarts sur 24 h au pas de 10 min, sans point pendant les trous de la source de
 *     secours ; trou (« silent ») et retard (âge d'horloge au-delà du seuil) aux bonnes heures, et les
 *     alertes des 24 dernières heures qui les disent ; satellites par constellation cohérents avec l'état ;
 *   - le PPP fictif : convergence (précision qui s'améliore avec le temps, ambiguïtés fixées ensuite),
 *     base muette sans calcul, base sans référence sans écart, hauteur déclarée fausse de Lyon visible
 *     une fois convergée ; courbe de 2 h au pas d'une minute ;
 *   - le code (src/demo_calculs.c, src/routes_demo_calculs.c ; dossier donné en argument) n'ouvre aucun
 *     fichier, n'écrit rien, ne télécharge rien, n'appelle ni Ginan, ni gnss-ssr, ni le caster.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demo.h"
#include "demo_calculs.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Heure fixe de l'essai : lundi 21 décembre 2026, 10:00 UTC. */
static const int64_t T0 = 1797847200;

static json_t *champ(const json_t *o, const char *k)
{
	return json_object_get(o, k);
}

static bool vrai(const json_t *o, const char *k)
{
	return json_is_true(json_object_get(o, k));
}

static double reel(const json_t *o, const char *k)
{
	json_t *v = json_object_get(o, k);
	return json_is_number(v) ? json_number_value(v) : NAN;
}

/* Chaque élément du tableau est un objet marqué « demo »: true. */
static bool tous_demo(const json_t *a)
{
	if (!json_is_array(a))
		return false;
	size_t i;
	json_t *x;
	json_array_foreach(a, i, x) if (!json_is_object(x) || !vrai(x, "demo")) return false;
	return true;
}

static json_t *source_nommee(const json_t *ssr, const char *nom)
{
	size_t i;
	json_t *x;
	json_array_foreach(champ(ssr, "sources"), i, x) if (!strcmp(json_string_value(champ(x, "name")) ? json_string_value(champ(x, "name")) : "", nom)) return x;
	return nullptr;
}

static void essai_determinisme(void)
{
	for (int64_t t = T0; t < T0 + 86400; t += 3607) {
		json_t *a = nullptr, *b = nullptr, *c = nullptr, *d = nullptr;
		CHECK(mh_demo_ssr_vue(&a, t) == 0 && mh_demo_ssr_vue(&b, t) == 0);
		CHECK(mh_demo_ginan_vue(&c, t) == 0 && mh_demo_ginan_vue(&d, t) == 0);
		char *sa = json_dumps(a, JSON_SORT_KEYS), *sb = json_dumps(b, JSON_SORT_KEYS);
		char *sc = json_dumps(c, JSON_SORT_KEYS), *sd = json_dumps(d, JSON_SORT_KEYS);
		CHECK(sa && sb && !strcmp(sa, sb));
		CHECK(sc && sd && !strcmp(sc, sd));
		free(sa);
		free(sb);
		free(sc);
		free(sd);
		json_decref(a);
		json_decref(b);
		json_decref(c);
		json_decref(d);
	}
	/* L'heure avance : le document change (âges, compteurs). */
	json_t *a = nullptr, *b = nullptr;
	CHECK(mh_demo_ssr_vue(&a, T0) == 0 && mh_demo_ssr_vue(&b, T0 + 60) == 0);
	CHECK(!json_equal(a, b));
	json_decref(a);
	json_decref(b);
}

static void essai_ssr(void)
{
	json_t *v;
	CHECK(mh_demo_ssr_vue(&v, T0) == 0);
	CHECK(vrai(v, "active") && vrai(v, "demo"));
	json_t *ssr = champ(v, "ssr"), *cfg = champ(ssr, "config");
	CHECK(vrai(ssr, "demo") && vrai(cfg, "demo") && vrai(cfg, "enabled") && vrai(cfg, "ginan_enabled"));
	CHECK(!strcmp(json_string_value(champ(cfg, "ginan_orbit_mountpoint")), ""));
	json_t *src = champ(ssr, "sources");
	CHECK(json_array_size(src) == MH_DEMO_SSR_NB_SOURCES && tous_demo(src));
	size_t i;
	json_t *x;
	int ssr_n = 0, eph_n = 0, observ = 0;
	json_array_foreach(src, i, x)
	{
		const char *k = json_string_value(champ(x, "kind"));
		ssr_n += k && !strcmp(k, "ssr");
		eph_n += k && !strcmp(k, "eph");
		observ += k && !strcmp(k, "ssr") && !(reel(x, "weight") > 0);
		CHECK(vrai(champ(x, "state"), "demo"));
		/* Hôtes inventés seulement (RFC 2606) ; jamais un mot de passe rendu. */
		const char *h = json_string_value(champ(x, "host"));
		CHECK(!h || (strlen(h) > 8 && !strcmp(h + strlen(h) - 8, ".example")));
		CHECK(champ(x, "password") == nullptr && champ(x, "output_password") == nullptr);
		if (!strcmp(k, "ssr")) {
			json_t *d = champ(x, "daily");
			CHECK(json_array_size(d) == 6);
			json_t *rms = champ(champ(x, "state"), "rms");
			CHECK(json_array_size(rms) == 4);
		}
	}
	CHECK(ssr_n == 5 && eph_n == 1 && observ == 2);
	json_t *g = source_nommee(ssr, "ginan");
	CHECK(g && !strcmp(json_string_value(champ(g, "kind")), "ssr") && reel(g, "weight") == 0.0);
	/* Ginan : bon depuis deux jours seulement (jour 2 aux écarts élevés). */
	json_t *gd = champ(g, "daily");
	json_t *j2 = json_array_get(gd, 2);
	CHECK(reel(j2, "ok_samples") / reel(j2, "samples") < 0.9);
	CHECK(reel(json_array_get(gd, 1), "ok_samples") / reel(json_array_get(gd, 1), "samples") >= 0.9);
	/* Combiné, consommateurs, Ginan. */
	json_t *st = champ(ssr, "state");
	CHECK(!strcmp(json_string_value(champ(st, "status")), "publishing") && vrai(st, "demo"));
	CHECK(json_array_size(champ(st, "sats")) == (size_t)reel(st, "n_sats") && reel(st, "n_sats") > 40);
	CHECK(reel(champ(ssr, "consumers"), "ppp_bases") == MH_DEMO_PPP_NB);
	json_t *gi = champ(ssr, "ginan");
	CHECK(vrai(gi, "demo") && vrai(champ(gi, "stream"), "live") && tous_demo(champ(gi, "stations")) && tous_demo(champ(gi, "skipped")));
	CHECK(json_array_size(champ(gi, "stations")) == 9 && json_array_size(champ(gi, "skipped")) == 2);

	/* Historique : 24 h au pas de 10 min, points dans la fenêtre, n de 1 à 10. */
	json_t *h = champ(v, "history");
	CHECK(vrai(h, "enabled") && vrai(h, "demo") && reel(h, "step_s") == MH_DEMO_SSR_PAS_S && reel(h, "hours") == 24);
	CHECK(json_array_size(champ(h, "sources")) == 5 && tous_demo(champ(h, "sources")));
	json_array_foreach(champ(h, "sources"), i, x)
	{
		json_t *pts = champ(x, "points");
		CHECK(json_array_size(pts) >= 120 && json_array_size(pts) <= 146);
		size_t k;
		json_t *p;
		const char *prec = "";
		json_array_foreach(pts, k, p)
		{
			double n = reel(p, "n");
			CHECK(n >= 1 && n <= 10);
			CHECK(fabs(reel(p, "along")) < 0.2 && fabs(reel(p, "radial")) < 0.2);
			const char *at = json_string_value(champ(p, "at"));
			CHECK(at && strcmp(at, prec) > 0);
			prec = at ? at : prec;
		}
	}
	/* La source de secours a moins de points : ses trous. */
	size_t na = json_array_size(champ(json_array_get(champ(h, "sources"), 0), "points"));
	size_t nd = json_array_size(champ(json_array_get(champ(h, "sources"), 3), "points"));
	CHECK(nd < na);
	/* Flux : satellites par constellation = satellites de l'état. */
	json_t *fl = champ(v, "streams");
	CHECK(json_array_size(fl) == MH_DEMO_SSR_NB_SOURCES && tous_demo(fl));
	json_array_foreach(fl, i, x)
	{
		json_t *s = champ(x, "sats_by_system"), *etat = champ(json_array_get(src, i), "state");
		double somme = reel(s, "G") + reel(s, "E") + reel(s, "R") + reel(s, "C");
		const char *k = json_string_value(champ(x, "kind"));
		if (!strcmp(k, "ssr"))
			CHECK(somme == reel(etat, "n_sats"));
		CHECK(json_array_size(champ(x, "messages")) >= 3 && reel(x, "bitrate_bps") >= 0);
	}
	/* Alertes : 24 h de trous (toutes les 2 h) et de retards (toutes les 90 min), la plus récente d'abord. */
	json_t *al = champ(v, "alerts");
	CHECK(tous_demo(al));
	int trous = 0, retards = 0;
	const char *prec = "9999";
	json_array_foreach(al, i, x)
	{
		const char *k = json_string_value(champ(x, "kind")), *f = json_string_value(champ(x, "from"));
		trous += !strcmp(k, "gap");
		retards += !strcmp(k, "late");
		CHECK(f && strcmp(f, prec) <= 0);
		prec = f ? f : prec;
		CHECK(strstr(json_string_value(champ(x, "text")), "fictif") != nullptr);
	}
	CHECK(trous >= 11 && trous <= 13);
	CHECK(retards >= 15 && retards <= 17);
	json_decref(v);
}

/* Trou de la source D et retard de la source C : état, âge, alerte en cours, aux bonnes heures. */
static void essai_trou_retard(void)
{
	int vus_trou = 0, vus_retard = 0;
	for (int64_t t = T0; t < T0 + 3 * 3600; t += 97) {
		int64_t debut;
		bool trou = mh_demo_ssr_trou(t, &debut), retard = mh_demo_ssr_retard(t, nullptr);
		CHECK(!trou || (debut <= t && t < debut + MH_DEMO_TROU_DUREE_S));
		json_t *v;
		CHECK(mh_demo_ssr_vue(&v, t) == 0);
		json_t *ssr = champ(v, "ssr");
		json_t *d = json_array_get(champ(ssr, "sources"), 3), *c = json_array_get(champ(ssr, "sources"), 2);
		const char *sd = json_string_value(champ(champ(d, "state"), "status"));
		CHECK(!strcmp(sd, trou ? "silent" : "up"));
		double age = reel(champ(c, "state"), "age_clock_s");
		CHECK(retard ? age > MH_DEMO_RETARD_SEUIL_S : age < MH_DEMO_RETARD_SEUIL_S);
		/* Une alerte « trou » en cours si et seulement si la source D est dans un trou ; de même pour le retard. */
		int trou_en_cours = 0, retard_en_cours = 0;
		size_t ia;
		json_t *al;
		json_array_foreach(champ(v, "alerts"), ia, al) if (vrai(al, "ongoing"))
		{
			bool g = !strcmp(json_string_value(champ(al, "kind")), "gap");
			trou_en_cours += g;
			retard_en_cours += !g;
		}
		CHECK(trou_en_cours == (trou ? 1 : 0));
		CHECK(retard_en_cours == (retard ? 1 : 0));
		vus_trou += trou;
		vus_retard += retard;
		json_decref(v);
	}
	CHECK(vus_trou > 5 && vus_retard > 5);
}

static void essai_ppp(void)
{
	/* Convergence : précision qui s'améliore, ambiguïtés fixées ensuite, pour chaque base qui diffuse. */
	for (int k = 0; k < MH_DEMO_PPP_NB; k++) {
		mh_demo_ppp p;
		mh_demo_ppp_a(k, T0, &p);
		if (!p.flux) {
			CHECK(!strcmp(p.status, "down") && !strcmp(mh_demo_bases[p.base].mp, "DEMO08"));
			continue;
		}
		int64_t t = p.debut;
		double prec = 1e9;
		bool fixe_vu = false, retour = false;
		for (int64_t e = 0; e < 3600; e += 30) {
			mh_demo_ppp q;
			mh_demo_ppp_a(k, t + e, &q);
			CHECK(q.debut == t);
			CHECK(q.sig_u <= prec + 1e-9);
			prec = q.sig_u;
			retour = retour || (fixe_vu && !q.fixe);
			fixe_vu = fixe_vu || q.fixe;
			CHECK(!q.fixe || (q.ratio >= 2.5 && q.amb_fixees > 0 && q.amb_fixees <= q.amb_total));
			CHECK(q.fixe == !strcmp(q.status, "fixed"));
		}
		CHECK(fixe_vu && !retour);
		CHECK(prec < 0.03);
		/* Lyon : hauteur déclarée fausse de 7,2 cm, visible une fois convergé. */
		mh_demo_ppp q;
		mh_demo_ppp_a(k, t + 3500, &q);
		if (!strcmp(mh_demo_bases[q.base].mp, "DEMO05"))
			CHECK(fabs(q.du - 0.072) < 0.02);
		else
			CHECK(fabs(q.du) < 0.03);
	}
	json_t *v;
	CHECK(mh_demo_ginan_vue(&v, T0) == 0);
	CHECK(vrai(v, "active") && vrai(v, "demo"));
	json_t *ppp = champ(v, "ppp"), *b = champ(ppp, "bases");
	CHECK(vrai(ppp, "demo") && json_array_size(b) == MH_DEMO_PPP_NB && tous_demo(b));
	CHECK(reel(champ(ppp, "settings"), "offset_warn_m") == 0.05);
	size_t i;
	json_t *x;
	json_array_foreach(b, i, x)
	{
		const char *mp = json_string_value(champ(x, "mountpoint"));
		if (!strcmp(mp, "DEMO04"))
			CHECK(!vrai(x, "has_reference") && json_is_null(champ(x, "de")) && json_is_number(champ(x, "sigma_e")));
		else if (!strcmp(mp, "DEMO08"))
			CHECK(!strcmp(json_string_value(champ(x, "status")), "down") && champ(x, "de") == nullptr);
		else
			CHECK(vrai(x, "has_reference") && json_is_number(champ(x, "de")) && json_is_number(champ(x, "ratio")));
	}
	json_t *cv = champ(v, "convergence");
	CHECK(json_array_size(cv) == MH_DEMO_PPP_NB && tous_demo(cv));
	json_array_foreach(cv, i, x)
	{
		size_t n = json_array_size(champ(x, "points"));
		bool muette = !strcmp(json_string_value(champ(x, "mountpoint")), "DEMO08");
		CHECK(muette ? n == 0 : n == MH_DEMO_CONV_DUREE_S / MH_DEMO_CONV_PAS_S + 1);
		CHECK(json_is_object(champ(x, "declared")) && muette == json_is_null(champ(x, "ppp")));
	}
	CHECK(json_array_size(champ(v, "bases")) == MH_DEMO_NB_BASES && tous_demo(champ(v, "bases")));
	json_t *svc = json_array_get(champ(champ(champ(v, "resources"), "observation"), "services"), 0);
	CHECK(!strcmp(json_string_value(champ(svc, "service")), "ginan") && reel(svc, "mem_bytes") > 1e9);
	json_decref(v);
}

/* Code sans commentaires ni contenu des chaînes. */
static char *code_seul(const char *chemin)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	char *t = calloc(1, 1 << 20);
	size_t n = t ? fread(t, 1, (1 << 20) - 1, f) : 0;
	fclose(f);
	if (!t)
		return nullptr;
	char *o = t;
	for (size_t i = 0; i < n;) {
		if (t[i] == '/' && t[i + 1] == '*') {
			char *e = strstr(t + i + 2, "*/");
			i = e ? (size_t)(e - t) + 2 : n;
		} else if (t[i] == '/' && t[i + 1] == '/') {
			while (i < n && t[i] != '\n')
				i++;
		} else if (t[i] == '"') {
			i++;
			while (i < n && t[i] != '"')
				i += t[i] == '\\' ? 2 : 1;
			i++;
			*o++ = '"';
			*o++ = '"';
		} else {
			*o++ = t[i++];
		}
	}
	*o = 0;
	return t;
}

static void essai_sans_effet(const char *dossier)
{
	static const char *const FICHIERS[] = {"demo_calculs.c", "routes_demo_calculs.c"};
	/* Aucun fichier ouvert, aucune écriture, aucun programme lancé, aucun téléchargement ; ni Ginan
	 * (mh_ginan_*), ni caster, ni sourcetable, ni requête en base, ni client HTTP ou NTRIP. */
	static const char *const INTERDITS[] = {"fopen", "open(", "openat", "write", "rename", "unlink", "mkdir", "popen",
						"system(", "exec", "fork", "mh_ginan_", "mh_ssr_", "mh_ppp_", "caster", "sourcetable",
						"mh_q(", "mh_qt(", "PQexec", "mh_db_begin", "mh_info", "socket", "connect(",
						"mh_http_", "ntrip", "curl", "getenv"};
	for (size_t k = 0; k < sizeof FICHIERS / sizeof FICHIERS[0]; k++) {
		char chemin[512];
		snprintf(chemin, sizeof chemin, "%s/%s", dossier, FICHIERS[k]);
		char *code = code_seul(chemin);
		CHECK(code != nullptr);
		if (!code)
			continue;
		for (size_t m = 0; m < sizeof INTERDITS / sizeof INTERDITS[0]; m++)
			if (strstr(code, INTERDITS[m])) {
				failures++;
				fprintf(stderr, "%s : « %s » interdit dans les calculs fictifs\n", chemin, INTERDITS[m]);
			}
		checks++;
		free(code);
	}
}

int main(int argc, char **argv)
{
	essai_determinisme();
	essai_ssr();
	essai_trou_retard();
	essai_ppp();
	essai_sans_effet(argc > 1 ? argv[1] : "src");
	printf("test_demo_calculs : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
