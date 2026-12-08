/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées extérieures du DNS dynamique (src/dns_repartition.c, src/dns_fournisseur.c) :
 *   octet 0 = 0 : réglage JSON gardé en base : lu strictement ; s'il est accepté, il se réécrit et se
 *                 relit à l'identique ;
 *   octet 0 = 1 : état gardé en base, relu strictement puis réécrit à l'identique ;
 *   octet 0 = 2 : réponse hostile de Cloudflare : refusée ou lue, jamais plus de 32 enregistrements,
 *                 adresses canoniques, types cohérents ;
 *   octet 0 = 3 : réponse hostile d'OVH (liste d'identifiants, enregistrement) ;
 *   octet 0 = 4 : sauvegarde d'origine relue strictement ;
 *   octet 0 = 5 : réponses hostiles du partage pondéré de Cloudflare (réserves, équilibreurs) puis plan :
 *                 refusées ou lues, jamais plus de 16 origines, plan sans suppression avant la création
 *                 de l'équilibreur, parts de somme 100 ;
 *   octet 0 = 0xF0 : différence en liste simple (mh_dnsf_plan_calculer) entre une liste lue et une liste voulue
 *                 tirées des octets : créer, puis TTL, puis supprimer ; appliqué, le plan donne exactement la
 *                 liste voulue (adresses et TTL), et ne supprime jamais ce qui est voulu sauf un doublon ;
 *   octet 0 = 0xF1 : nettoyage (mh_dnsf_plan_nettoyage) ajouté à un plan déjà rempli : équilibreur AVANT réserve,
 *                 jamais au-delà de MH_DNSF_OPS_MAX, rien de changé en cas de refus ;
 *   octet 0 = 0xF2 : parts du partage pondéré (mh_dnsr_parts) : somme exactement 100, chacune ≥ 1, refus de 0 ou
 *                 plus de 100 serveurs ; poids égaux = parts à un point près ;
 *   octet 0 >= 6 (autres) : un groupe tiré des octets, des mesures tirées des octets (en liste simple ou pondéré) : les
 *                 propriétés du calcul tiennent (jamais d'écriture vide, liste ordonnée sans doublon, plan sans
 *                 suppression de ce qui est voulu, parts pondérées de somme 100 et chacune ≥ 1).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "dns_fournisseur.h"
#include "dns_repartition.h"
#include "json.h"

#include "mh_common.h"

/* adresse tirée d'un octet : IPv4 ou IPv6, parfois illisible ou non canonique (refus attendu) */
static void adresse_de(uint8_t b, char *out, size_t cap)
{
	switch (b >> 6) {
	case 0:
		snprintf(out, cap, "192.0.2.%u", (unsigned)(b & 63) + 1);
		break;
	case 1:
		snprintf(out, cap, "2001:db8::%x", (unsigned)(b & 63) + 1);
		break;
	case 2:
		snprintf(out, cap, "198.51.100.%u", (unsigned)(b & 7) + 1);
		break;
	default:
		snprintf(out, cap, (b & 1) ? "2001:DB8::1" : "pas-une-ip");
	}
}

static void plan_simple(const uint8_t *d, size_t n)
{
	if (n < 3)
		return;
	mh_dnsf_liste cur = {.n = (size_t)(d[0] % (MH_DNSF_ENR_MAX + 1))};
	size_t nv = (size_t)(d[1] % (MH_DNSF_ENR_MAX + 4));
	const bool vide_ok = d[2] & 1;
	size_t k = 3;
	for (size_t i = 0; i < cur.n; i++, k += 2) {
		uint8_t a = k < n ? d[k] : (uint8_t)i, t = k + 1 < n ? d[k + 1] : 60;
		adresse_de((uint8_t)(a & 0x7f), cur.v[i].contenu, sizeof cur.v[i].contenu); /* lue : toujours canonique */
		snprintf(cur.v[i].type, sizeof cur.v[i].type, "%s", strchr(cur.v[i].contenu, ':') ? "AAAA" : "A");
		snprintf(cur.v[i].id, sizeof cur.v[i].id, "r%zu", i);
		cur.v[i].ttl = 30u + t;
	}
	mh_dnsf_voulu vo[MH_DNSF_ENR_MAX + 4];
	for (size_t i = 0; i < nv; i++, k += 2) {
		uint8_t a = k < n ? d[k] : (uint8_t)(i * 7), t = k + 1 < n ? d[k + 1] : 60;
		adresse_de(a, vo[i].contenu, sizeof vo[i].contenu);
		vo[i].ttl = 30u + t;
	}
	mh_dnsf_plan p;
	const char *e = mh_dnsf_plan_calculer(&cur, vo, nv, vide_ok, &p);
	if (e) {
		if (strcmp(e, "plan_too_large") != 0 && strcmp(e, "empty_list") != 0 && strcmp(e, "invalid_address") != 0)
			abort();
		return;
	}
	if (p.n > MH_DNSF_OPS_MAX || (nv == 0 && !vide_ok))
		abort();
	/* ordre : créer, puis TTL, puis supprimer */
	int rang = 0;
	for (size_t i = 0; i < p.n; i++) {
		int r = p.v[i].t == MH_DNSF_CREER ? 0 : p.v[i].t == MH_DNSF_TTL ? 1 : p.v[i].t == MH_DNSF_SUPPRIMER ? 2 : 9;
		if (r == 9 || r < rang)
			abort();
		rang = r;
	}
	/* appliqué sur la liste lue, le plan donne exactement la liste voulue */
	mh_dnsf_enr res[MH_DNSF_ENR_MAX * 3];
	size_t nr = 0;
	for (size_t i = 0; i < cur.n; i++)
		res[nr++] = cur.v[i];
	for (size_t i = 0; i < p.n; i++) {
		const mh_dnsf_op *o = &p.v[i];
		if (o->t == MH_DNSF_CREER) {
			if (nr >= sizeof res / sizeof *res || o->enr.id[0])
				abort();
			res[nr++] = o->enr;
		} else {
			size_t j = 0;
			while (j < nr && strcmp(res[j].id, o->enr.id) != 0)
				j++;
			if (j == nr || !o->enr.id[0])
				abort(); /* une opération sur un enregistrement qui n'existe pas */
			if (o->t == MH_DNSF_TTL)
				res[j].ttl = o->enr.ttl;
			else
				res[j] = res[--nr];
		}
	}
	if (nr != nv)
		abort();
	for (size_t i = 0; i < nv; i++) {
		size_t vus = 0;
		for (size_t j = 0; j < nr; j++)
			if (!strcmp(res[j].contenu, vo[i].contenu)) {
				vus++;
				if (res[j].ttl != vo[i].ttl ||
				    strcmp(res[j].type, strchr(vo[i].contenu, ':') ? "AAAA" : "A") != 0)
					abort();
			}
		if (vus != 1)
			abort();
	}
}

static void plan_nettoyage(const uint8_t *d, size_t n)
{
	if (n < 2)
		return;
	mh_dnsf_pondere_etat st;
	memset(&st, 0, sizeof st);
	st.lb = d[0] & 1;
	st.pool = (d[0] >> 1) & 1;
	snprintf(st.lb_id, sizeof st.lb_id, "lb%u", (unsigned)d[1]);
	snprintf(st.pool_id, sizeof st.pool_id, "p%u", (unsigned)d[1]);
	mh_dnsf_plan p;
	memset(&p, 0, sizeof p);
	p.n = (size_t)(d[1] % (MH_DNSF_OPS_MAX + 1));
	for (size_t i = 0; i < p.n; i++)
		p.v[i].t = MH_DNSF_CREER;
	const size_t avant = p.n, besoin = (st.lb ? 1u : 0u) + (st.pool ? 1u : 0u);
	const char *e = mh_dnsf_plan_nettoyage(&st, &p);
	if (avant + besoin > MH_DNSF_OPS_MAX) {
		if (!e || strcmp(e, "plan_too_large") != 0 || p.n > MH_DNSF_OPS_MAX)
			abort();
		return;
	}
	if (e || p.n != avant + besoin)
		abort();
	size_t i = avant;
	if (st.lb && (p.v[i].t != MH_DNSF_LB_SUPPRIMER || strcmp(p.v[i++].enr.id, st.lb_id) != 0))
		abort(); /* l'équilibreur part AVANT la réserve qu'il utilise */
	if (st.pool && (p.v[i].t != MH_DNSF_POOL_SUPPRIMER || strcmp(p.v[i].enr.id, st.pool_id) != 0))
		abort();
}

static void parts(const uint8_t *d, size_t n)
{
	if (n < 1)
		return;
	size_t m = d[0] % 120;
	uint32_t poids[120] = {0}; /* gcc-14 -O2 : « may be used uninitialized » quand m = 0 */
	bool egaux = true;
	for (size_t i = 0; i < m; i++) {
		size_t k = 1 + 2 * i;
		poids[i] = k + 1 < n ? (uint32_t)d[k] << 8 | d[k + 1] : 100u;
		if (i && poids[i] != poids[0])
			egaux = false;
	}
	uint8_t pct[120];
	bool ok = mh_dnsr_parts(poids, m, pct);
	if (m == 0 || m > 100) {
		if (ok)
			abort();
		return;
	}
	if (!ok)
		abort(); /* 1 à 100 serveurs : toujours possible (chacun au moins 1 %) */
	uint32_t tot = 0, mini = 100, maxi = 0;
	for (size_t i = 0; i < m; i++) {
		if (pct[i] < 1)
			abort();
		tot += pct[i];
		mini = pct[i] < mini ? pct[i] : mini;
		maxi = pct[i] > maxi ? pct[i] : maxi;
	}
	if (tot != 100 || (egaux && maxi - mini > 1))
		abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void reglage(const char *s, size_t n)
{
	json_t *j = mh_json_parse_serde(s, n);
	if (!j)
		return;
	mh_dnsr_reglage r, r2;
	char err[200];
	if (mh_dnsr_reglage_de_json(j, &r, err, sizeof err)) {
		json_t *v = mh_dnsr_reglage_vers_json(&r);
		if (!v || !mh_dnsr_reglage_de_json(v, &r2, err, sizeof err))
			abort();
		json_t *v2 = mh_dnsr_reglage_vers_json(&r2);
		if (!v2 || !json_equal(v, v2))
			abort();
		json_decref(v2);
		json_decref(v);
		if (!mh_dnsr_reglage_ok(&r, err, sizeof err))
			abort();
	}
	json_decref(j);
}

static void etat(const char *s, size_t n)
{
	json_t *j = mh_json_parse_serde(s, n);
	if (!j)
		return;
	mh_dnsr_groupe g;
	mh_dnsr_groupe_defaut(&g);
	g.n = 3;
	for (size_t i = 0; i < 3; i++)
		snprintf(g.s[i].nom, sizeof g.s[i].nom, "s%zu", i);
	mh_dnsr_etat e, e2;
	if (mh_dnsr_etat_de_json(j, &g, &e)) {
		json_t *v = mh_dnsr_etat_vers_json(&g, &e);
		if (!v || !mh_dnsr_etat_de_json(v, &g, &e2) || e2.a_publie != e.a_publie ||
		    e2.dernier_changement != e.dernier_changement)
			abort();
		json_decref(v);
	}
	json_decref(j);
}

static void verifier_liste(const mh_dnsf_liste *l)
{
	if (l->n > MH_DNSF_ENR_MAX)
		abort();
	for (size_t i = 0; i < l->n; i++) {
		char c[MH_DNSR_ADRESSE_MAX];
		bool v6 = strchr(l->v[i].contenu, ':') != nullptr;
		if (!mh_dnsr_adresse_canon(l->v[i].contenu, c) || strcmp(c, l->v[i].contenu) != 0 ||
		    strcmp(l->v[i].type, v6 ? "AAAA" : "A") != 0 || !l->v[i].id[0])
			abort();
	}
}

static void fournisseur(uint8_t sel, const char *s, size_t n)
{
	json_t *j = mh_json_parse_serde(s, n);
	if (!j)
		return;
	mh_dnsf_liste l;
	if (sel == 2) {
		const char *e = mh_dnsf_cloudflare_liste(j, "ntrip.exemple.org", &l);
		if (!e)
			verifier_liste(&l);
	} else if (sel == 3) {
		int64_t ids[MH_DNSF_ENR_MAX];
		size_t ni;
		if (!mh_dnsf_ovh_ids(j, ids, &ni) && ni > MH_DNSF_ENR_MAX)
			abort();
		mh_dnsf_enr e;
		if (!mh_dnsf_ovh_enr(j, "ntrip", "A", &e) && (strcmp(e.type, "A") != 0 || strchr(e.contenu, ':')))
			abort();
	} else {
		mh_dnsf_liste l2;
		if (mh_dnsf_liste_de_json(j, &l)) {
			json_t *v = mh_dnsf_liste_vers_json(&l);
			if (!v || !mh_dnsf_liste_de_json(v, &l2) || l2.n != l.n)
				abort();
			json_decref(v);
		}
	}
	json_decref(j);
}

static void pondere(const char *s, size_t n)
{
	/* le texte est coupé en deux réponses (réserves, équilibreurs) au premier saut de ligne */
	const char *nl = memchr(s, '\n', n);
	size_t a = nl ? (size_t)(nl - s) : n;
	json_t *jp = mh_json_parse_serde(s, a), *jl = nl ? mh_json_parse_serde(nl + 1, n - a - 1) : nullptr;
	mh_dnsf_pondere_etat st;
	memset(&st, 0, sizeof st);
	if (jp && !mh_dnsf_cloudflare_pools(jp, "mh-ntrip-exemple-org", &st)) {
		if (st.no > MH_DNSR_SERVEURS_MAX)
			abort();
		for (size_t i = 0; i < st.no; i++) {
			char c[MH_DNSR_ADRESSE_MAX];
			if (!mh_dnsr_adresse_canon(st.orig[i].contenu, c) || st.orig[i].pct > 100)
				abort();
		}
		if (jl && !mh_dnsf_cloudflare_lbs(jl, "ntrip.exemple.org", &st) && st.lb && !st.pool)
			abort(); /* un équilibreur n'est jamais retenu sans la réserve du hub */
		json_t *v = mh_dnsf_pondere_vers_json(&st);
		json_decref(v);
		mh_dnsf_origine og[2] = {{.nom = "a", .contenu = "192.0.2.1", .pct = 60}, {.nom = "b", .contenu = "192.0.2.2", .pct = 40}};
		mh_dnsf_liste cur = {.n = 0}, vide = {.n = 0};
		if (n && ((uint8_t)s[0] & 1)) {
			cur.n = 1;
			snprintf(cur.v[0].id, sizeof cur.v[0].id, "r1");
			snprintf(cur.v[0].type, sizeof cur.v[0].type, "A");
			snprintf(cur.v[0].contenu, sizeof cur.v[0].contenu, "192.0.2.1");
			cur.v[0].ttl = 60;
		}
		mh_dnsf_plan p;
		if (!mh_dnsf_plan_pondere(&cur, &st, og, 2, 60, &p)) {
			bool lb_vu = st.lb;
			for (size_t i = 0; i < p.n; i++) {
				if (p.v[i].t == MH_DNSF_LB_CREER)
					lb_vu = true;
				if (p.v[i].t == MH_DNSF_SUPPRIMER && !lb_vu)
					abort(); /* jamais libérer le nom avant que l'équilibreur existe */
			}
		}
		if (mh_dnsf_plan_pondere(&vide, &st, og, 0, 60, &p) == nullptr)
			abort();
	}
	json_decref(jp);
	json_decref(jl);
}

static void calcul(const uint8_t *d, size_t n)
{
	if (n < 8)
		return;
	mh_dnsr_groupe g;
	mh_dnsr_groupe_defaut(&g);
	g.n = 1 + (size_t)(d[0] % MH_DNSR_SERVEURS_MAX);
	g.sains_min = 1 + (uint32_t)(d[1] % g.n);
	g.cycles_retrait = 1 + (uint32_t)(d[2] % 5);
	g.cycles_retour = 1 + (uint32_t)(d[3] % 5);
	g.intervalle_s = 30 + (uint32_t)(d[4] % 100);
	g.si_tous = (mh_dnsr_si_tous)(d[5] & 1);
	g.secours_seul = (d[5] >> 1) & 1;
	g.degrade_pct = (uint32_t)(d[6] % 101);
	g.repartition = ((d[5] >> 2) & 1) ? MH_DNSR_PONDERE : MH_DNSR_LISTE_SIMPLE;
	for (size_t i = 0; i < g.n; i++) {
		snprintf(g.s[i].nom, sizeof g.s[i].nom, "s%zu", i);
		g.s[i].poids = d[(7 + i) % n] % 3 ? (uint32_t)d[(7 + i) % n] : 0;
		g.s[i].role = (mh_dnsr_role)(d[(8 + i) % n] % 3);
	}
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	int64_t now = 1000000, der = 0;
	for (size_t k = 7; k + g.n <= n; k += g.n) {
		mh_dnsr_sante o[MH_DNSR_SERVEURS_MAX];
		for (size_t i = 0; i < g.n; i++)
			o[i] = (mh_dnsr_sante)(d[k + i] % 4);
		now += 1 + d[k] % 90;
		mh_dnsr_resultat r;
		if (mh_dnsr_pas(&g, o, now, &e, &r) != 0)
			abort();
		if (r.d == MH_DNSR_ECRIRE) {
			if (r.voulue.n == 0 || r.voulue.n > g.n || (der && now - der < (int64_t)g.intervalle_s))
				abort();
			for (size_t i = 1; i < r.voulue.n; i++)
				if (r.voulue.idx[i] <= r.voulue.idx[i - 1] || r.voulue.idx[i] >= g.n)
					abort();
			if (g.repartition == MH_DNSR_PONDERE) {
				uint32_t tot = 0;
				for (size_t i = 0; i < r.voulue.n; i++) {
					tot += r.voulue.pct[i];
					if (r.voulue.pct[i] < 1)
						abort();
				}
				if (tot != 100)
					abort();
			}
			der = now;
			mh_dnsr_valider(&g, &e, &r.voulue, now);
		}
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0)
		return 0;
	const char *s = (const char *)data + 1;
	switch (data[0]) {
	case 0:
		reglage(s, size - 1);
		break;
	case 1:
		etat(s, size - 1);
		break;
	case 2:
	case 3:
	case 4:
		fournisseur(data[0], s, size - 1);
		break;
	case 5:
		pondere(s, size - 1);
		break;
	case 0xF0:
		plan_simple(data + 1, size - 1);
		break;
	case 0xF1:
		plan_nettoyage(data + 1, size - 1);
		break;
	case 0xF2:
		parts(data + 1, size - 1);
		break;
	default:
		calcul(data + 1, size - 1);
	}
	return 0;
}
