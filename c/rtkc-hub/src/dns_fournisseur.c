/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * DNS dynamique, couche fournisseur : voir dns_fournisseur.h. Formes d'API NON VÉRIFIÉES contre le
 * vrai fournisseur.
 */
#include <arpa/inet.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/dns.h>
#include <event2/event.h>
#include <event2/http.h>
#include <inttypes.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dns.h"
#include "dns_fournisseur.h"
#include "http.h"
#include "json.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ parties pures */

bool mh_dnsf_sous_domaine(const char *nom, const char *zone, char *out, size_t cap)
{
	if (!mh_dnsr_nom_dans_zone(nom, zone))
		return false;
	size_t n = strlen(nom), z = strlen(zone);
	size_t l = n == z ? 0 : n - z - 1;
	if (l >= cap)
		return false;
	memcpy(out, nom, l);
	out[l] = 0;
	return true;
}

static bool texte_borne(const json_t *v, size_t max, const char **s)
{
	if (!json_is_string(v) || json_string_length(v) == 0 || json_string_length(v) > max ||
	    strlen(json_string_value(v)) != json_string_length(v))
		return false;
	*s = json_string_value(v);
	return true;
}

static bool id_ok(const char *s)
{
	size_t n = strlen(s);
	if (n == 0 || n > 63)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_'))
			return false;
	}
	return true;
}

/* Adresse lue chez le fournisseur : mise sous forme canonique ; le type annoncé doit être le bon. */
static bool adresse_et_type(const char *type, const char *contenu, char canon[MH_DNSR_ADRESSE_MAX])
{
	if (!mh_dnsr_adresse_canon(contenu, canon))
		return false;
	return !strcmp(type, strchr(canon, ':') ? "AAAA" : "A");
}

static bool minuscules_egal(const char *a, const char *b)
{
	for (; *a && *b; a++, b++) {
		char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
		char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
		if (x != y)
			return false;
	}
	return !*a && !*b;
}

const char *mh_dnsf_cloudflare_liste(const json_t *rep, const char *nom, mh_dnsf_liste *out)
{
	out->n = 0;
	const json_t *rows = json_is_object(rep) ? json_object_get(rep, "result") : nullptr;
	if (!json_is_array(rows) || !json_is_true(json_object_get(rep, "success")))
		return "invalid_response";
	const json_t *ri = json_object_get(rep, "result_info");
	if (json_is_object(ri)) {
		const json_t *tp = json_object_get(ri, "total_pages");
		if (tp && (!json_is_integer(tp) || json_integer_value(tp) > 1))
			return "too_many_records";
	}
	if (json_array_size(rows) > 100) /* une page (per_page=100) ; seuls A et AAAA comptent dans le plafond de 32 */
		return "too_many_records";
	for (size_t i = 0; i < json_array_size(rows); i++) {
		const json_t *o = json_array_get(rows, i);
		const char *id, *type, *name, *content;
		if (!json_is_object(o) || !texte_borne(json_object_get(o, "id"), 63, &id) || !id_ok(id) ||
		    !texte_borne(json_object_get(o, "type"), 16, &type) ||
		    !texte_borne(json_object_get(o, "name"), 253, &name) || !minuscules_egal(name, nom))
			return "invalid_response";
		if (!strcmp(type, "CNAME"))
			return "cname_present";
		if (strcmp(type, "A") != 0 && strcmp(type, "AAAA") != 0)
			continue;
		const json_t *ttl = json_object_get(o, "ttl"), *px = json_object_get(o, "proxied");
		if (!texte_borne(json_object_get(o, "content"), 45, &content) || !json_is_integer(ttl) ||
		    json_integer_value(ttl) < 1 || json_integer_value(ttl) > 2147483647 || (px && !json_is_boolean(px)))
			return "invalid_response";
		if (json_is_true(px))
			return "proxied_record";
		if (out->n >= MH_DNSF_ENR_MAX)
			return "too_many_records";
		mh_dnsf_enr *e = &out->v[out->n];
		memset(e, 0, sizeof *e);
		if (!adresse_et_type(type, content, e->contenu))
			return "invalid_response";
		snprintf(e->id, sizeof e->id, "%s", id);
		snprintf(e->type, sizeof e->type, "%s", type);
		e->ttl = (uint32_t)json_integer_value(ttl);
		out->n++;
	}
	return nullptr;
}

const char *mh_dnsf_ovh_ids(const json_t *rep, int64_t *ids, size_t *n)
{
	*n = 0;
	if (!json_is_array(rep) || json_array_size(rep) > MH_DNSF_ENR_MAX)
		return json_is_array(rep) ? "too_many_records" : "invalid_response";
	for (size_t i = 0; i < json_array_size(rep); i++) {
		const json_t *v = json_array_get(rep, i);
		if (!json_is_integer(v) || json_integer_value(v) <= 0)
			return "invalid_response";
		ids[(*n)++] = (int64_t)json_integer_value(v);
	}
	return nullptr;
}

const char *mh_dnsf_ovh_enr(const json_t *rep, const char *sous, const char *type, mh_dnsf_enr *out)
{
	const json_t *id = json_is_object(rep) ? json_object_get(rep, "id") : nullptr;
	const json_t *ttl = json_is_object(rep) ? json_object_get(rep, "ttl") : nullptr;
	const char *ft, *sd, *target;
	const json_t *sdv = json_is_object(rep) ? json_object_get(rep, "subDomain") : nullptr;
	if (!json_is_integer(id) || json_integer_value(id) <= 0 || !json_is_integer(ttl) || json_integer_value(ttl) < 0 ||
	    json_integer_value(ttl) > 2147483647 || !texte_borne(json_object_get(rep, "fieldType"), 16, &ft) ||
	    strcmp(ft, type) != 0 || !texte_borne(json_object_get(rep, "target"), 45, &target))
		return "invalid_response";
	/* sous-domaine vide (apex) : chaîne vide, ou absent */
	if (sdv && json_is_string(sdv))
		sd = json_string_value(sdv);
	else if (!sdv || json_is_null(sdv))
		sd = "";
	else
		return "invalid_response";
	if (strcmp(sd, sous) != 0)
		return "invalid_response";
	memset(out, 0, sizeof *out);
	if (!adresse_et_type(type, target, out->contenu))
		return "invalid_response";
	snprintf(out->id, sizeof out->id, "%" PRId64, (int64_t)json_integer_value(id));
	snprintf(out->type, sizeof out->type, "%s", type);
	out->ttl = (uint32_t)json_integer_value(ttl);
	return nullptr;
}

const char *mh_dnsf_plan_calculer(const mh_dnsf_liste *courant, const mh_dnsf_voulu *voulu, size_t nv, bool vide_ok,
				  mh_dnsf_plan *out)
{
	out->n = 0;
	if (nv == 0 && !vide_ok)
		return "empty_list";
	if (nv > MH_DNSF_ENR_MAX)
		return "plan_too_large";
	for (size_t i = 0; i < nv; i++) {
		char c[MH_DNSR_ADRESSE_MAX];
		if (!mh_dnsr_adresse_canon(voulu[i].contenu, c) || strcmp(c, voulu[i].contenu) != 0)
			return "invalid_address";
		for (size_t k = 0; k < i; k++)
			if (!strcmp(voulu[k].contenu, voulu[i].contenu))
				return "invalid_address";
	}
	bool utilise[MH_DNSF_ENR_MAX] = {false};
	/* créer d'abord ce qui manque */
	for (size_t i = 0; i < nv; i++) {
		bool trouve = false;
		for (size_t k = 0; k < courant->n && !trouve; k++)
			if (!utilise[k] && !strcmp(courant->v[k].contenu, voulu[i].contenu)) {
				utilise[k] = true;
				trouve = true;
				continue;
			}
		if (trouve)
			continue;
		if (out->n >= MH_DNSF_OPS_MAX)
			return "plan_too_large";
		mh_dnsf_op *o = &out->v[out->n++];
		memset(o, 0, sizeof *o);
		o->t = MH_DNSF_CREER;
		snprintf(o->enr.type, sizeof o->enr.type, "%s", strchr(voulu[i].contenu, ':') ? "AAAA" : "A");
		snprintf(o->enr.contenu, sizeof o->enr.contenu, "%s", voulu[i].contenu);
		o->enr.ttl = voulu[i].ttl;
	}
	/* puis les TTL à corriger */
	for (size_t i = 0; i < nv; i++)
		for (size_t k = 0; k < courant->n; k++)
			if (utilise[k] && !strcmp(courant->v[k].contenu, voulu[i].contenu) && courant->v[k].ttl != voulu[i].ttl) {
				if (out->n >= MH_DNSF_OPS_MAX)
					return "plan_too_large";
				mh_dnsf_op *o = &out->v[out->n++];
				memset(o, 0, sizeof *o);
				o->t = MH_DNSF_TTL;
				o->enr = courant->v[k];
				o->enr.ttl = voulu[i].ttl;
			}
	/* enfin supprimer ce qui n'est plus voulu (ou en double) */
	for (size_t k = 0; k < courant->n; k++)
		if (!utilise[k]) {
			if (out->n >= MH_DNSF_OPS_MAX)
				return "plan_too_large";
			mh_dnsf_op *o = &out->v[out->n++];
			memset(o, 0, sizeof *o);
			o->t = MH_DNSF_SUPPRIMER;
			o->enr = courant->v[k];
		}
	return nullptr;
}

void mh_dnsf_cred_effacer(json_t *cred)
{
	if (json_is_string(cred)) {
		/* jansson garde la chaîne dans une copie allouée, modifiable : effacée sur place */
		char *p = (char *)json_string_value(cred);
		if (p)
			mh_wipe(p, json_string_length(cred));
		return;
	}
	if (json_is_object(cred)) {
		const char *k;
		json_t *v;
		json_object_foreach(cred, k, v)
			mh_dnsf_cred_effacer(v);
	} else if (json_is_array(cred)) {
		for (size_t i = 0; i < json_array_size(cred); i++)
			mh_dnsf_cred_effacer(json_array_get(cred, i));
	}
}

json_t *mh_dnsf_liste_vers_json(const mh_dnsf_liste *l)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < l->n; i++) {
		json_t *o = json_pack("{s:s, s:s, s:i}", "type", l->v[i].type, "contenu", l->v[i].contenu, "ttl",
				      (json_int_t)l->v[i].ttl);
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

bool mh_dnsf_liste_de_json(const json_t *j, mh_dnsf_liste *out)
{
	out->n = 0;
	if (!json_is_array(j) || json_array_size(j) > MH_DNSF_ENR_MAX)
		return false;
	for (size_t i = 0; i < json_array_size(j); i++) {
		const json_t *o = json_array_get(j, i);
		const char *type, *contenu;
		const json_t *ttl = json_is_object(o) ? json_object_get(o, "ttl") : nullptr;
		if (!json_is_object(o) || json_object_size(o) != 3 || !texte_borne(json_object_get(o, "type"), 7, &type) ||
		    !texte_borne(json_object_get(o, "contenu"), 45, &contenu) || !json_is_integer(ttl) ||
		    json_integer_value(ttl) < 0 || json_integer_value(ttl) > 2147483647)
			return false;
		mh_dnsf_enr *e = &out->v[out->n];
		memset(e, 0, sizeof *e);
		if (!adresse_et_type(type, contenu, e->contenu) || strcmp(e->contenu, contenu) != 0)
			return false;
		snprintf(e->type, sizeof e->type, "%s", type);
		e->ttl = (uint32_t)json_integer_value(ttl);
		out->n++;
	}
	return true;
}


/* ------------------------------------------------------------------ partage pondéré (parties pures) */

bool mh_dnsf_pondere_possible(const char *fournisseur)
{
	return fournisseur && !strcmp(fournisseur, "cloudflare");
}

bool mh_dnsf_nom_pool(const char *nom, char *out, size_t cap)
{
	size_t n = nom ? strlen(nom) : 0;
	if (n == 0 || n + 4 > cap)
		return false;
	memcpy(out, "mh-", 3);
	for (size_t i = 0; i < n; i++)
		out[3 + i] = nom[i] == '.' ? '-' : nom[i];
	out[3 + n] = 0;
	return true;
}

static bool texte_id(const json_t *v, char *dst, size_t cap)
{
	const char *s;
	if (!texte_borne(v, 63, &s) || !id_ok(s) || strlen(s) >= cap)
		return false;
	snprintf(dst, cap, "%s", s);
	return true;
}

const char *mh_dnsf_cloudflare_pools(const json_t *rep, const char *nom_pool, mh_dnsf_pondere_etat *st)
{
	st->pool = false;
	st->pool_id[0] = 0;
	st->no = 0;
	const json_t *rows = json_is_object(rep) ? json_object_get(rep, "result") : nullptr;
	if (!json_is_array(rows) || !json_is_true(json_object_get(rep, "success")))
		return "invalid_response";
	const json_t *ri = json_object_get(rep, "result_info");
	if (json_is_object(ri)) {
		const json_t *tp = json_object_get(ri, "total_pages");
		if (tp && (!json_is_integer(tp) || json_integer_value(tp) > 1))
			return "too_many_records";
	}
	if (json_array_size(rows) > 100)
		return "too_many_records";
	for (size_t i = 0; i < json_array_size(rows); i++) {
		const json_t *o = json_array_get(rows, i);
		const char *name;
		if (!json_is_object(o) || !texte_borne(json_object_get(o, "name"), 253, &name))
			return "invalid_response";
		if (strcmp(name, nom_pool) != 0)
			continue;
		if (st->pool)
			return "invalid_response"; /* deux réserves de même nom : jamais */
		/* seulement une réserve créée par le hub (marque dans la description) : celle d'un autre n'est ni reprise,
		 * ni changée, ni supprimée */
		const json_t *de = json_object_get(o, "description");
		if (!json_is_string(de) || strcmp(json_string_value(de), MH_DNSF_MARQUE_POOL) != 0)
			return "foreign_pool";
		const json_t *og = json_object_get(o, "origins");
		if (!texte_id(json_object_get(o, "id"), st->pool_id, sizeof st->pool_id) || !json_is_array(og) ||
		    json_array_size(og) > MH_DNSR_SERVEURS_MAX)
			return "invalid_response";
		st->no = 0;
		for (size_t k = 0; k < json_array_size(og); k++) {
			const json_t *x = json_array_get(og, k);
			const char *nm, *ad;
			const json_t *w = json_is_object(x) ? json_object_get(x, "weight") : nullptr;
			const json_t *en = json_is_object(x) ? json_object_get(x, "enabled") : nullptr;
			if (!json_is_object(x) || !texte_borne(json_object_get(x, "name"), 63, &nm) ||
			    !texte_borne(json_object_get(x, "address"), 45, &ad) || !json_is_number(w) ||
			    json_number_value(w) < 0.0 || json_number_value(w) > 1.0 || (en && !json_is_boolean(en)))
				return "invalid_response";
			mh_dnsf_origine *r = &st->orig[st->no];
			memset(r, 0, sizeof *r);
			snprintf(r->nom, sizeof r->nom, "%s", nm);
			if (!mh_dnsr_adresse_canon(ad, r->contenu))
				return "invalid_response";
			/* une origine désactivée ne reçoit rien : part 0, donc différente de toute part voulue */
			r->pct = en && !json_is_true(en) ? 0 : (uint32_t)(json_number_value(w) * 100.0 + 0.5);
			st->no++;
		}
		st->pool = true;
	}
	return nullptr;
}

const char *mh_dnsf_cloudflare_lbs(const json_t *rep, const char *nom, mh_dnsf_pondere_etat *st)
{
	st->lb = false;
	st->lb_id[0] = 0;
	st->lb_ttl = 0;
	const json_t *rows = json_is_object(rep) ? json_object_get(rep, "result") : nullptr;
	if (!json_is_array(rows) || !json_is_true(json_object_get(rep, "success")))
		return "invalid_response";
	const json_t *ri = json_object_get(rep, "result_info");
	if (json_is_object(ri)) {
		const json_t *tp = json_object_get(ri, "total_pages");
		if (tp && (!json_is_integer(tp) || json_integer_value(tp) > 1))
			return "too_many_records";
	}
	if (json_array_size(rows) > 100)
		return "too_many_records";
	for (size_t i = 0; i < json_array_size(rows); i++) {
		const json_t *o = json_array_get(rows, i);
		const char *name;
		if (!json_is_object(o) || !texte_borne(json_object_get(o, "name"), 253, &name))
			return "invalid_response";
		if (!minuscules_egal(name, nom))
			continue;
		if (st->lb)
			return "invalid_response";
		const json_t *dp = json_object_get(o, "default_pools"), *ttl = json_object_get(o, "ttl");
		if (!texte_id(json_object_get(o, "id"), st->lb_id, sizeof st->lb_id) || !json_is_array(dp) ||
		    (ttl && (!json_is_integer(ttl) || json_integer_value(ttl) < 0 || json_integer_value(ttl) > 2147483647)))
			return "invalid_response";
		/* seulement un équilibreur à nous : branché sur la seule réserve du hub */
		const char *p0 = json_array_size(dp) == 1 && json_is_string(json_array_get(dp, 0))
					 ? json_string_value(json_array_get(dp, 0))
					 : nullptr;
		if (!st->pool || !p0 || strcmp(p0, st->pool_id) != 0)
			return "foreign_load_balancer";
		st->lb_ttl = ttl ? (uint32_t)json_integer_value(ttl) : 0;
		st->lb = true;
	}
	return nullptr;
}

static bool origines_egales(const mh_dnsf_pondere_etat *st, const mh_dnsf_origine *orig, size_t no)
{
	if (st->no != no)
		return false;
	for (size_t i = 0; i < no; i++) {
		bool ok = false;
		for (size_t k = 0; k < st->no && !ok; k++)
			ok = !strcmp(st->orig[k].contenu, orig[i].contenu) && st->orig[k].pct == orig[i].pct &&
			     !strcmp(st->orig[k].nom, orig[i].nom);
		if (!ok)
			return false;
	}
	return true;
}

static mh_dnsf_op *op_ajouter(mh_dnsf_plan *p, mh_dnsf_op_type t)
{
	if (p->n >= MH_DNSF_OPS_MAX)
		return nullptr;
	mh_dnsf_op *o = &p->v[p->n++];
	memset(o, 0, sizeof *o);
	o->t = t;
	return o;
}

const char *mh_dnsf_plan_pondere(const mh_dnsf_liste *courant, const mh_dnsf_pondere_etat *st,
				 const mh_dnsf_origine *orig, size_t no, uint32_t ttl, mh_dnsf_plan *out)
{
	out->n = 0;
	out->no = 0;
	if (no == 0)
		return "empty_list";
	if (no > MH_DNSR_SERVEURS_MAX)
		return "plan_too_large";
	uint32_t somme = 0;
	for (size_t i = 0; i < no; i++) {
		char c[MH_DNSR_ADRESSE_MAX];
		if (!mh_dnsr_adresse_canon(orig[i].contenu, c) || strcmp(c, orig[i].contenu) != 0 ||
		    !mh_dnsr_id_ok(orig[i].nom))
			return "invalid_address";
		for (size_t k = 0; k < i; k++)
			if (!strcmp(orig[k].contenu, orig[i].contenu) || !strcmp(orig[k].nom, orig[i].nom))
				return "invalid_address";
		if (orig[i].pct < 1 || orig[i].pct > 100)
			return "invalid_weights";
		somme += orig[i].pct;
	}
	if (somme != 100)
		return "invalid_weights";
	memcpy(out->orig, orig, no * sizeof *orig);
	out->no = no;
	mh_dnsf_op *o = nullptr;
	bool reserve_ok = true;
	if (!st->pool) {
		o = op_ajouter(out, MH_DNSF_POOL_CREER);
		reserve_ok = o != nullptr;
	} else if (!origines_egales(st, orig, no)) {
		o = op_ajouter(out, MH_DNSF_POOL_MAJ);
		reserve_ok = o != nullptr;
		if (o)
			snprintf(o->enr.id, sizeof o->enr.id, "%s", st->pool_id);
	}
	if (!reserve_ok)
		return "plan_too_large";
	if (!st->lb) {
		o = op_ajouter(out, MH_DNSF_LB_CREER);
		if (!o)
			return "plan_too_large";
		if (st->pool)
			snprintf(o->enr.id, sizeof o->enr.id, "%s", st->pool_id);
		o->enr.ttl = ttl;
	} else if (st->lb_ttl != ttl) {
		o = op_ajouter(out, MH_DNSF_LB_TTL);
		if (!o)
			return "plan_too_large";
		snprintf(o->enr.id, sizeof o->enr.id, "%s", st->lb_id);
		o->enr.ttl = ttl;
	}
	/* en dernier : libérer le nom des enregistrements simples (jamais avant que l'équilibreur existe) */
	for (size_t k = 0; k < courant->n; k++) {
		o = op_ajouter(out, MH_DNSF_SUPPRIMER);
		if (!o)
			return "plan_too_large";
		o->enr = courant->v[k];
	}
	return nullptr;
}

const char *mh_dnsf_plan_nettoyage(const mh_dnsf_pondere_etat *st, mh_dnsf_plan *p)
{
	if (st->lb) {
		mh_dnsf_op *o = op_ajouter(p, MH_DNSF_LB_SUPPRIMER);
		if (!o)
			return "plan_too_large";
		snprintf(o->enr.id, sizeof o->enr.id, "%s", st->lb_id);
	}
	if (st->pool) {
		mh_dnsf_op *o = op_ajouter(p, MH_DNSF_POOL_SUPPRIMER);
		if (!o)
			return "plan_too_large";
		snprintf(o->enr.id, sizeof o->enr.id, "%s", st->pool_id);
	}
	return nullptr;
}

json_t *mh_dnsf_pondere_vers_json(const mh_dnsf_pondere_etat *st)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < st->no; i++) {
		json_t *o = json_pack("{s:s, s:s, s:i}", "serveur", st->orig[i].nom, "adresse", st->orig[i].contenu, "pct",
				      (json_int_t)st->orig[i].pct);
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a ? json_pack("{s:b, s:o, s:b, s:i}", "reserve", st->pool, "origines", a, "equilibreur", st->lb,
			     "ttl", (json_int_t)st->lb_ttl)
		 : nullptr;
}

json_t *mh_dnsf_plan_vers_json(const mh_dnsf_plan *p)
{
	static const char *const NOM[] = {"creer",       "ttl",         "supprimer",       "reserve_creer",    "reserve_maj",
					  "reserve_supprimer", "equilibreur_creer", "equilibreur_ttl", "equilibreur_supprimer"};
	json_t *a = json_array();
	for (size_t i = 0; a && i < p->n; i++) {
		json_t *o = json_pack("{s:s, s:s, s:s, s:i}", "op", NOM[p->v[i].t], "type", p->v[i].enr.type, "contenu",
				      p->v[i].enr.contenu, "ttl", (json_int_t)p->v[i].enr.ttl);
		if (o && (p->v[i].t == MH_DNSF_POOL_CREER || p->v[i].t == MH_DNSF_POOL_MAJ)) {
			json_t *og = json_array();
			for (size_t k = 0; og && k < p->no; k++) {
				json_t *x = json_pack("{s:s, s:s, s:i}", "serveur", p->orig[k].nom, "adresse", p->orig[k].contenu, "pct",
						      (json_int_t)p->orig[k].pct);
				if (!x || json_array_append_new(og, x) != 0) { /* jamais une origine perdue en silence */
					json_decref(og);
					og = nullptr;
				}
			}
			if (!og || json_object_set_new(o, "origines", og) != 0) {
				json_decref(o);
				o = nullptr;
			}
		}
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

/* ------------------------------------------------------------------ client HTTP (méthode, corps) */

enum { REQ_TIMEOUT_S = 7, MAX_BODY = 65536, CORPS_MAX = 4096 };

typedef struct {
	struct event_base *base;
	bool done, headers, too_long, failed, timeout;
	int status;
	mh_buf body;
} echange;

static void sur_delai(evutil_socket_t fd, short ev, void *arg)
{
	(void)fd;
	(void)ev;
	echange *x = arg;
	x->timeout = true;
	event_base_loopbreak(x->base);
}

static int sur_tete(struct evhttp_request *req, void *arg)
{
	echange *x = arg;
	x->headers = true;
	x->status = evhttp_request_get_response_code(req);
	return 0;
}

static void sur_erreur(enum evhttp_request_error e, void *arg)
{
	echange *x = arg;
	x->failed = true;
	if (e == EVREQ_HTTP_DATA_TOO_LONG)
		x->too_long = true;
}

static void sur_fin(struct evhttp_request *req, void *arg)
{
	echange *x = arg;
	x->done = true;
	if (req && !x->failed && evhttp_request_get_response_code(req) > 0) {
		x->status = evhttp_request_get_response_code(req);
		x->headers = true;
		struct evbuffer *b = evhttp_request_get_input_buffer(req);
		size_t n = evbuffer_get_length(b);
		if (n > MAX_BODY) {
			x->too_long = true;
		} else if (n) {
			if (mh_buf_reserve(&x->body, n) == 0 && evbuffer_remove(b, x->body.data + x->body.len, n) == (int)n) {
				x->body.len += n;
				x->body.data[x->body.len] = '\0';
			} else {
				x->failed = true;
			}
		}
	} else {
		x->failed = true;
	}
	event_base_loopbreak(x->base);
}

static bool est_ip(const char *h)
{
	unsigned char b[16];
	return inet_pton(AF_INET, h, b) == 1 || inet_pton(AF_INET6, h, b) == 1;
}

static enum evhttp_cmd_type type_de(const char *m)
{
	return !strcmp(m, "GET") ? EVHTTP_REQ_GET
	       : !strcmp(m, "POST") ? EVHTTP_REQ_POST
	       : !strcmp(m, "PUT") ? EVHTTP_REQ_PUT
	       : !strcmp(m, "PATCH") ? EVHTTP_REQ_PATCH
						 : EVHTTP_REQ_DELETE;
}

int64_t mh_dnsf_horloge_ms(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Une requête : nullptr et le JSON lu (nullptr si corps vide), ou le code d'échec. Le statut non 2xx
 * est « provider_refused » ; le texte du fournisseur n'est jamais gardé. `a->echeance_ms` borne la requête
 * entière (résolution du nom, connexion, TLS, réponse) : jamais plus de 7 s, jamais au-delà de l'échéance. */
static const char *envoyer(const mh_dnsf_acces *a, const char *methode, const char *url, const char *const *hdr,
			   const char *corps, json_t **out)
{
	*out = nullptr;
	int64_t delai_ms = (int64_t)REQ_TIMEOUT_S * 1000;
	if (a->echeance_ms > 0) {
		int64_t reste = a->echeance_ms - mh_dnsf_horloge_ms();
		if (reste <= 0)
			return "deadline_exceeded";
		if (reste < delai_ms)
			delai_ms = reste;
	}
	struct timeval tv = {(time_t)(delai_ms / 1000), (suseconds_t)((delai_ms % 1000) * 1000)};
	const char *err = "transport_failed";
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(url, 0);
	struct evdns_base *dnsb = nullptr;
	struct evhttp_connection *cn = nullptr;
	SSL_CTX *ctx = nullptr;
	struct event *t = nullptr;
	struct event_base *base = event_base_new();
	echange x = {.base = base};
	mh_buf_init(&x.body, MAX_BODY + 1);
	if (!u || !base)
		goto out;
	const char *scheme = evhttp_uri_get_scheme(u), *host = evhttp_uri_get_host(u);
	bool tls = scheme && !strcmp(scheme, "https");
	if (!scheme || (!tls && strcmp(scheme, "http") != 0) || !host || !*host || evhttp_uri_get_userinfo(u))
		goto out;
	int port = evhttp_uri_get_port(u);
	if (port < 0)
		port = tls ? 443 : 80;
	if (port == 0 || port > 65535)
		goto out;
	/* un nom (pas une adresse) se résout par la boucle d'événements : sans dnsbase, libevent appellerait getaddrinfo,
	 * BLOQUANT, hors de tout délai */
	if (!est_ip(host)) {
		dnsb = evdns_base_new(base, EVDNS_BASE_DISABLE_WHEN_INACTIVE |
						    (a->resolveur ? 0 : EVDNS_BASE_INITIALIZE_NAMESERVERS));
		if (!dnsb || (a->resolveur && evdns_base_nameserver_ip_add(dnsb, a->resolveur) != 0))
			goto out;
	}
	if (tls) {
		ctx = SSL_CTX_new(TLS_client_method());
		if (!ctx || SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 ||
		    SSL_CTX_set_default_verify_paths(ctx) != 1)
			goto out;
		SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
		SSL *ssl = SSL_new(ctx);
		if (!ssl)
			goto out;
		bool ok = est_ip(host) ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), host) == 1
				       : SSL_set_tlsext_host_name(ssl, host) == 1 && SSL_set1_host(ssl, host) == 1;
		struct bufferevent *bev = ok ? bufferevent_openssl_socket_new(base, -1, ssl, BUFFEREVENT_SSL_CONNECTING,
									      BEV_OPT_CLOSE_ON_FREE | BEV_OPT_DEFER_CALLBACKS)
					     : nullptr;
		if (!bev) {
			SSL_free(ssl);
			goto out;
		}
		bufferevent_openssl_set_allow_dirty_shutdown(bev, 1);
		cn = evhttp_connection_base_bufferevent_new(base, dnsb, bev, host, (uint16_t)port);
	} else {
		cn = evhttp_connection_base_new(base, dnsb, host, (uint16_t)port);
	}
	if (!cn)
		goto out;
	/* le minuteur de l'échange (tv, ci-dessous) tombe le premier : « deadline_exceeded » ; celui de libevent (une
	 * seconde de plus) ne sert que de filet */
	struct timeval tv_cn = {tv.tv_sec + 1, tv.tv_usec};
	evhttp_connection_set_timeout_tv(cn, &tv_cn);
	evhttp_connection_set_retries(cn, 0);
	evhttp_connection_set_max_body_size(cn, MAX_BODY);
	evhttp_connection_set_max_headers_size(cn, (ev_ssize_t)MH_HTTPC_MAX_HEAD);
	struct evhttp_request *req = evhttp_request_new(sur_fin, &x);
	if (!req)
		goto out;
	evhttp_request_set_header_cb(req, sur_tete);
	evhttp_request_set_error_cb(req, sur_erreur);
	struct evkeyvalq *h = evhttp_request_get_output_headers(req);
	char hostport[300];
	bool v6 = strchr(host, ':') != nullptr;
	if (port == (tls ? 443 : 80))
		snprintf(hostport, sizeof hostport, v6 ? "[%s]" : "%s", host);
	else
		snprintf(hostport, sizeof hostport, v6 ? "[%s]:%d" : "%s:%d", host, port);
	bool mauvais = evhttp_add_header(h, "Host", hostport) != 0 || evhttp_add_header(h, "Accept", "application/json") != 0 ||
		       evhttp_add_header(h, "User-Agent", "RTK Community-hub") != 0 ||
		       evhttp_add_header(h, "Connection", "close") != 0;
	for (size_t k = 0; hdr && hdr[k] && !mauvais; k += 2)
		mauvais = evhttp_add_header(h, hdr[k], hdr[k + 1]) != 0;
	if (corps && !mauvais) {
		char longueur[24];
		snprintf(longueur, sizeof longueur, "%zu", strlen(corps));
		mauvais = evhttp_add_header(h, "Content-Type", "application/json") != 0 ||
			  evhttp_add_header(h, "Content-Length", longueur) != 0 ||
			  evbuffer_add(evhttp_request_get_output_buffer(req), corps, strlen(corps)) != 0;
	}
	mh_buf uri;
	mh_buf_init(&uri, 8192);
	const char *path = evhttp_uri_get_path(u), *q = evhttp_uri_get_query(u);
	mh_buf_puts(&uri, path && *path ? path : "/");
	if (q) {
		mh_buf_putc(&uri, '?');
		mh_buf_puts(&uri, q);
	}
	if (mauvais || mh_buf_failed(&uri)) {
		mh_buf_free(&uri);
		evhttp_request_free(req);
		goto out;
	}
	t = evtimer_new(base, sur_delai, &x);
	if (!t || evtimer_add(t, &tv) != 0) {
		mh_buf_free(&uri);
		evhttp_request_free(req);
		goto out;
	}
	int mk = evhttp_make_request(cn, req, type_de(methode), uri.data);
	mh_buf_free(&uri);
	if (mk != 0)
		goto out; /* req libérée par libevent */
	while (!x.done && !x.timeout)
		if (event_base_dispatch(base) < 0)
			break;
	if (x.timeout && !x.done) {
		err = "deadline_exceeded";
		goto out;
	}
	if (!x.done)
		goto out;
	if (x.headers && (x.status < 200 || x.status > 299)) {
		err = "provider_refused";
		goto out;
	}
	if (x.too_long) {
		err = "response_too_large";
		goto out;
	}
	if (x.failed || !x.headers || mh_buf_failed(&x.body))
		goto out;
	if (x.body.len == 0) {
		err = nullptr;
		goto out;
	}
	*out = mh_json_parse_serde(x.body.data, x.body.len);
	err = *out ? nullptr : "invalid_response";
out:
	if (t)
		event_free(t);
	if (cn)
		evhttp_connection_free(cn);
	if (dnsb) {
		/* une résolution encore en cours (échéance tombée pendant la résolution) tient une référence sur la connexion :
		 * elle est terminée en échec, et ses rappels (différés) passent avant de libérer la boucle */
		evdns_base_free(dnsb, 1);
		(void)event_base_loop(base, EVLOOP_NONBLOCK);
	}
	SSL_CTX_free(ctx);
	if (u)
		evhttp_uri_free(u);
	if (base)
		event_base_free(base);
	mh_buf_free(&x.body);
	return err;
}

/* ------------------------------------------------------------------ session fournisseur */

typedef struct {
	const mh_dnsf_acces *a;
	bool cf;
	const char *base;
	char zid[40];     /* Cloudflare : identifiant de la zone */
	char aid[64];     /* Cloudflare : identifiant du compte (réserves du partage pondéré) */
	char pool_id[64]; /* Cloudflare : réserve créée pendant ce plan */
	int64_t ovh_ecart; /* OVH : heure du serveur (/auth/time) moins l'heure locale, ajouté à chaque signature */
	char sous[256];   /* OVH : sous-domaine */
} sess;

static const char *base_de(const mh_dnsf_acces *a)
{
	if (a->base)
		return a->base;
	return !strcmp(a->fournisseur, "cloudflare") ? "https://api.cloudflare.com/client/v4" : "https://eu.api.ovh.com/1.0";
}

/* Requête signée ou authentifiée sur `chemin` (commence par « / »). */
static const char *requete(sess *s, const char *methode, const char *chemin, const char *corps, json_t **rep)
{
	char url[1024];
	if (snprintf(url, sizeof url, "%s%s", s->base, chemin) >= (int)sizeof url)
		return "invalid_name";
	if (s->cf) {
		const char *tok = mh_dns_field(s->a->cred, "api_token");
		if (!tok)
			return "invalid_credentials";
		char auth[4200];
		snprintf(auth, sizeof auth, "Bearer %s", tok);
		const char *hdr[] = {"Authorization", auth, nullptr};
		const char *e = envoyer(s->a, methode, url, hdr, corps, rep);
		mh_wipe(auth, sizeof auth);
		return e;
	}
	const char *ak = mh_dns_field(s->a->cred, "application_key"), *secret = mh_dns_field(s->a->cred, "application_secret"),
		   *ck = mh_dns_field(s->a->cred, "consumer_key");
	if (!ak || !secret || !ck)
		return "invalid_credentials";
	/* heure d'OVH au moment de CETTE requête : l'heure locale plus l'écart mesuré à l'ouverture (une session lente
	 * ne signe pas avec une heure figée) */
	const int64_t heure = (int64_t)time(nullptr) + s->ovh_ecart;
	mh_buf in;
	mh_buf_init(&in, 0);
	mh_buf_putf(&in, "%s+%s+%s+%s+%s+%" PRId64, secret, ck, methode, url, corps ? corps : "", heure);
	unsigned char d[SHA_DIGEST_LENGTH];
	char sig[3 + 2 * SHA_DIGEST_LENGTH + 1], ts[32];
	bool ok = !mh_buf_failed(&in) && SHA1((const unsigned char *)in.data, in.len, d) != nullptr;
	if (in.data)
		mh_wipe(in.data, in.len);
	mh_buf_free(&in);
	if (!ok)
		return "transport_failed";
	memcpy(sig, "$1$", 3);
	for (int k = 0; k < SHA_DIGEST_LENGTH; k++)
		snprintf(sig + 3 + 2 * k, 3, "%02x", d[k]);
	snprintf(ts, sizeof ts, "%" PRId64, heure);
	const char *hdr[] = {"X-Ovh-Application", ak, "X-Ovh-Consumer", ck, "X-Ovh-Timestamp", ts,
			     "X-Ovh-Signature", sig, nullptr};
	return envoyer(s->a, methode, url, hdr, corps, rep);
}

static const char *ouvrir(sess *s, const mh_dnsf_acces *a, const char *nom)
{
	memset(s, 0, sizeof *s);
	s->a = a;
	s->base = base_de(a);
	if (!a->zone || !mh_dns_valid_zone(a->zone, strlen(a->zone)) || !nom || !mh_dnsr_nom_dans_zone(nom, a->zone) ||
	    !mh_dnsr_nom_dns_ok(nom))
		return "invalid_name";
	if (!a->fournisseur || !a->cred)
		return "invalid_provider";
	json_t *rep = nullptr;
	if (!strcmp(a->fournisseur, "cloudflare")) {
		s->cf = true;
		char ch[512];
		snprintf(ch, sizeof ch, "/zones?name=%s&page=1&per_page=5", a->zone);
		const char *e = requete(s, "GET", ch, nullptr, &rep);
		if (e)
			return e;
		e = mh_dns_cloudflare_result(rep, a->zone);
		const json_t *id = !e ? json_object_get(json_array_get(json_object_get(rep, "result"), 0), "id") : nullptr;
		if (!e && json_is_string(id)) {
			snprintf(s->zid, sizeof s->zid, "%s", json_string_value(id)); /* 32 hexa, contrôlés par check */
			const json_t *ac = json_object_get(json_array_get(json_object_get(rep, "result"), 0), "account");
			const json_t *ai = json_is_object(ac) ? json_object_get(ac, "id") : nullptr;
			if (json_is_string(ai) && json_string_length(ai) < sizeof s->aid && id_ok(json_string_value(ai)))
				snprintf(s->aid, sizeof s->aid, "%s", json_string_value(ai));
		} else if (!e)
			e = "invalid_response";
		json_decref(rep);
		return e;
	}
	if (!strcmp(a->fournisseur, "ovh")) {
		if (!mh_dnsf_sous_domaine(nom, a->zone, s->sous, sizeof s->sous))
			return "invalid_name";
		/* racine de la zone : la requête OVH porterait « subDomain= » vide, dont l'effet (filtre vide = tous les
		 * enregistrements de la zone ?) n'est pas vérifié sur la documentation d'OVH : refusé, rien n'est envoyé */
		if (!s->sous[0])
			return "apex_unsupported";
		/* heure locale prise à l'ENVOI : OVH date sa réponse à la réception de la requête ; prise au retour,
		 * un fournisseur lent (1 s ou plus) décalait l'écart d'autant et la signature suivante était refusée */
		const int64_t envoi = (int64_t)time(nullptr);
		const char *e = requete(s, "GET", "/auth/time", nullptr, &rep);
		if (e)
			return e;
		if (!json_is_integer(rep) || json_integer_value(rep) <= 0 || json_integer_value(rep) > (json_int_t)INT64_MAX / 2)
			e = "invalid_response";
		else
			s->ovh_ecart = (int64_t)json_integer_value(rep) - envoi;
		json_decref(rep);
		return e;
	}
	return "invalid_provider";
}

const char *mh_dnsf_lire(const mh_dnsf_acces *a, const char *nom, mh_dnsf_liste *out)
{
	out->n = 0;
	sess s;
	const char *e = ouvrir(&s, a, nom);
	if (e)
		return e;
	json_t *rep = nullptr;
	char ch[700];
	if (s.cf) {
		snprintf(ch, sizeof ch, "/zones/%s/dns_records?name=%s&per_page=100", s.zid, nom);
		if ((e = requete(&s, "GET", ch, nullptr, &rep)))
			return e;
		e = mh_dnsf_cloudflare_liste(rep, nom, out);
		json_decref(rep);
		return e;
	}
	/* OVH : une liste d'identifiants par type (CNAME pour le refus), puis un GET par enregistrement */
	static const char *const TYPES[] = {"CNAME", "A", "AAAA"};
	for (int t = 0; t < 3; t++) {
		int64_t ids[MH_DNSF_ENR_MAX];
		size_t ni = 0;
		snprintf(ch, sizeof ch, "/domain/zone/%s/record?fieldType=%s&subDomain=%s", a->zone, TYPES[t], s.sous);
		if ((e = requete(&s, "GET", ch, nullptr, &rep)))
			return e;
		e = mh_dnsf_ovh_ids(rep, ids, &ni);
		json_decref(rep);
		if (e)
			return e;
		if (t == 0 && ni > 0)
			return "cname_present";
		for (size_t i = 0; t > 0 && i < ni; i++) {
			if (out->n >= MH_DNSF_ENR_MAX)
				return "too_many_records";
			snprintf(ch, sizeof ch, "/domain/zone/%s/record/%" PRId64, a->zone, ids[i]);
			if ((e = requete(&s, "GET", ch, nullptr, &rep)))
				return e;
			e = mh_dnsf_ovh_enr(rep, s.sous, TYPES[t], &out->v[out->n]);
			json_decref(rep);
			if (e)
				return e;
			out->n++;
		}
	}
	return nullptr;
}

const char *mh_dnsf_lire_pondere(const mh_dnsf_acces *a, const char *nom, mh_dnsf_pondere_etat *st)
{
	memset(st, 0, sizeof *st);
	if (!mh_dnsf_pondere_possible(a->fournisseur))
		return "weighted_unsupported";
	sess s;
	const char *e = ouvrir(&s, a, nom);
	if (e)
		return e;
	char np[300], ch[700];
	if (!s.aid[0])
		return "invalid_response";
	if (!mh_dnsf_nom_pool(nom, np, sizeof np))
		return "invalid_name";
	json_t *rep = nullptr;
	snprintf(ch, sizeof ch, "/accounts/%s/load_balancers/pools", s.aid);
	if ((e = requete(&s, "GET", ch, nullptr, &rep)))
		return e;
	e = mh_dnsf_cloudflare_pools(rep, np, st);
	json_decref(rep);
	if (e)
		return e;
	snprintf(ch, sizeof ch, "/zones/%s/load_balancers", s.zid);
	if ((e = requete(&s, "GET", ch, nullptr, &rep)))
		return e;
	e = mh_dnsf_cloudflare_lbs(rep, nom, st);
	json_decref(rep);
	return e;
}

/* Origines voulues du plan, au format Cloudflare (poids de 0 à 1). */
static json_t *origines_cf(const mh_dnsf_plan *p)
{
	json_t *a = json_array();
	for (size_t k = 0; a && k < p->no; k++) {
		json_t *o = json_pack("{s:s, s:s, s:b, s:f}", "name", p->orig[k].nom, "address", p->orig[k].contenu,
				      "enabled", 1, "weight", (double)p->orig[k].pct / 100.0);
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

const char *mh_dnsf_appliquer(const mh_dnsf_acces *a, const char *nom, const mh_dnsf_plan *p, size_t *faites)
{
	*faites = 0;
	const bool ovh = a->fournisseur && !strcmp(a->fournisseur, "ovh");
	if (p->n == 0 && !(ovh && p->rafraichir))
		return nullptr;
	/* le partage pondéré n'existe que chez Cloudflare : jamais simulé ailleurs, rien n'est envoyé */
	for (size_t i = 0; i < p->n; i++)
		if (p->v[i].t >= MH_DNSF_POOL_CREER && !mh_dnsf_pondere_possible(a->fournisseur))
			return "weighted_unsupported";
	sess s;
	const char *e = ouvrir(&s, a, nom);
	if (e)
		return e;
	for (size_t i = 0; i < p->n; i++) {
		const mh_dnsf_op *o = &p->v[i];
		char ch[700], corps[CORPS_MAX];
		const char *meth;
		json_t *rep = nullptr, *b = nullptr;
		if (s.cf && o->t >= MH_DNSF_POOL_CREER) {
			if (!s.aid[0])
				return "invalid_response";
			char np[300];
			const char *pid = o->enr.id[0] ? o->enr.id : s.pool_id;
			if (o->t == MH_DNSF_POOL_CREER) {
				if (!mh_dnsf_nom_pool(nom, np, sizeof np))
					return "invalid_name";
				meth = "POST";
				snprintf(ch, sizeof ch, "/accounts/%s/load_balancers/pools", s.aid);
				json_t *og = origines_cf(p);
				b = og ? json_pack("{s:s, s:s, s:o, s:b, s:i, s:{s:s}}", "name", np, "description", MH_DNSF_MARQUE_POOL,
						   "origins", og, "enabled", 1, "minimum_origins", 1, "origin_steering", "policy",
						   "random")
				       : nullptr;
			} else if (o->t == MH_DNSF_POOL_MAJ) {
				meth = "PATCH";
				snprintf(ch, sizeof ch, "/accounts/%s/load_balancers/pools/%s", s.aid, o->enr.id);
				json_t *og = origines_cf(p);
				b = og ? json_pack("{s:o}", "origins", og) : nullptr;
			} else if (o->t == MH_DNSF_POOL_SUPPRIMER) {
				meth = "DELETE";
				snprintf(ch, sizeof ch, "/accounts/%s/load_balancers/pools/%s", s.aid, o->enr.id);
			} else if (o->t == MH_DNSF_LB_CREER) {
				if (!pid[0] || !id_ok(pid))
					return "invalid_response";
				meth = "POST";
				snprintf(ch, sizeof ch, "/zones/%s/load_balancers", s.zid);
				b = json_pack("{s:s, s:[s], s:s, s:b, s:i, s:s, s:b}", "name", nom, "default_pools", pid,
					      "fallback_pool", pid, "proxied", 0, "ttl", (json_int_t)o->enr.ttl, "steering_policy",
					      "off", "enabled", 1);
			} else if (o->t == MH_DNSF_LB_TTL) {
				meth = "PATCH";
				snprintf(ch, sizeof ch, "/zones/%s/load_balancers/%s", s.zid, o->enr.id);
				b = json_pack("{s:i}", "ttl", (json_int_t)o->enr.ttl);
			} else {
				meth = "DELETE";
				snprintf(ch, sizeof ch, "/zones/%s/load_balancers/%s", s.zid, o->enr.id);
			}
			if ((o->t == MH_DNSF_POOL_CREER || o->t == MH_DNSF_POOL_MAJ || o->t == MH_DNSF_LB_CREER ||
			     o->t == MH_DNSF_LB_TTL) && !b)
				return "transport_failed";
			if (o->t != MH_DNSF_POOL_CREER && o->t != MH_DNSF_LB_CREER && !id_ok(o->enr.id))
				return "invalid_response";
		} else if (s.cf) {
			if (o->t == MH_DNSF_CREER) {
				meth = "POST";
				snprintf(ch, sizeof ch, "/zones/%s/dns_records", s.zid);
				b = json_pack("{s:s, s:s, s:s, s:i, s:b}", "type", o->enr.type, "name", nom, "content",
					      o->enr.contenu, "ttl", (json_int_t)o->enr.ttl, "proxied", 0);
			} else if (o->t == MH_DNSF_TTL) {
				meth = "PATCH";
				snprintf(ch, sizeof ch, "/zones/%s/dns_records/%s", s.zid, o->enr.id);
				b = json_pack("{s:i}", "ttl", (json_int_t)o->enr.ttl);
			} else {
				meth = "DELETE";
				snprintf(ch, sizeof ch, "/zones/%s/dns_records/%s", s.zid, o->enr.id);
			}
		} else {
			if (o->t == MH_DNSF_CREER) {
				meth = "POST";
				snprintf(ch, sizeof ch, "/domain/zone/%s/record", a->zone);
				b = json_pack("{s:s, s:s, s:s, s:i}", "fieldType", o->enr.type, "subDomain", s.sous, "target",
					      o->enr.contenu, "ttl", (json_int_t)o->enr.ttl);
			} else if (o->t == MH_DNSF_TTL) {
				meth = "PUT";
				snprintf(ch, sizeof ch, "/domain/zone/%s/record/%s", a->zone, o->enr.id);
				b = json_pack("{s:i}", "ttl", (json_int_t)o->enr.ttl);
			} else {
				meth = "DELETE";
				snprintf(ch, sizeof ch, "/domain/zone/%s/record/%s", a->zone, o->enr.id);
			}
		}
		char *txt = b ? json_dumps(b, JSON_COMPACT | JSON_REAL_PRECISION(3)) : nullptr;
		json_decref(b);
		const bool sans_corps = o->t == MH_DNSF_SUPPRIMER || o->t == MH_DNSF_POOL_SUPPRIMER || o->t == MH_DNSF_LB_SUPPRIMER;
		if (!sans_corps && (!txt || strlen(txt) >= sizeof corps)) {
			free(txt);
			return "transport_failed";
		}
		if (txt)
			snprintf(corps, sizeof corps, "%s", txt);
		free(txt);
		/* l'identifiant d'un enregistrement ne sert que dans un chemin : jamais de caractère libre */
		if (o->t < MH_DNSF_POOL_CREER && o->t != MH_DNSF_CREER && !id_ok(o->enr.id))
			return "invalid_response";
		e = requete(&s, meth, ch, sans_corps ? nullptr : corps, &rep);
		if (!e && s.cf && rep && !json_is_true(json_object_get(rep, "success")))
			e = "provider_refused";
		if (!e && o->t == MH_DNSF_POOL_CREER) {
			/* la réserve créée sert à l'équilibreur qui suit */
			const json_t *r0 = json_is_object(rep) ? json_object_get(rep, "result") : nullptr;
			const json_t *pi = json_is_object(r0) ? json_object_get(r0, "id") : nullptr;
			if (json_is_string(pi) && json_string_length(pi) < sizeof s.pool_id && id_ok(json_string_value(pi)))
				snprintf(s.pool_id, sizeof s.pool_id, "%s", json_string_value(pi));
			else
				e = "invalid_response";
		}
		json_decref(rep);
		if (e)
			return e;
		(*faites)++;
	}
	if (!s.cf) { /* OVH : les changements ne sont publiés qu'après un « refresh » de la zone */
		char ch[300];
		json_t *rep = nullptr;
		snprintf(ch, sizeof ch, "/domain/zone/%s/refresh", a->zone);
		e = requete(&s, "POST", ch, nullptr, &rep);
		json_decref(rep);
		if (e)
			return !strcmp(e, "deadline_exceeded") ? e : "refresh_failed";
	}
	return nullptr;
}
