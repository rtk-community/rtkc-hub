/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Programme d'essai de l'IA interne (jamais installé) : passe au moteur des cas fabriqués, au format de
 * docs/hub-c/ia-interne-protocole.md (§ 4), et écrit ses dossiers en JSON. Il ne lit que ce que le hub
 * saurait (réseau, mesures, alertes), jamais « attendu », « recit » ni « genre » ; le jugement est fait
 * ailleurs, par tools/essai_interne_moteur.py.
 *
 *     mh-interne-essai CAS.json     { "nom du cas": {"dossiers": […], "rien_a_faire": […], …}, … }
 *     mh-interne-essai --base CAS   les réponses de GET /api/v1/ia-interne/causes pour chaque base de chaque cas :
 *                                   { "nom du cas": [{"mountpoint", "constat", "trajet", …}, …] }
 *     mh-interne-essai --table      la table des règles : forme, famille, classe, vie
 *     mh-interne-essai --cles       une clé par ligne sur l'entrée : connue ou inconnue, forme, famille
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "interne_causes.h"

#include "mh_common.h"

static json_t *lire(const json_t *o, const char *champ)
{
	json_t *v = json_object_get(o, champ);
	if (!v) {
		fprintf(stderr, "mh-interne-essai : champ « %s » absent\n", champ);
		exit(2);
	}
	return v;
}

/* Un âge, positif ; `sinon` pour null. */
static int64_t entier(const json_t *o, const char *champ, int64_t sinon)
{
	const json_t *v = lire(o, champ);
	return json_is_null(v) ? sinon : json_integer_value(v);
}

static mh_interne_nombre nombre(const json_t *o, const char *champ)
{
	const json_t *v = lire(o, champ);
	return json_is_null(v) ? (mh_interne_nombre){0} : (mh_interne_nombre){true, json_integer_value(v)};
}

/* Un champ que le format des cas n'a pas : absent, c'est « pas de mesure ». */
static mh_interne_nombre en_plus(const json_t *o, const char *champ)
{
	return json_object_get(o, champ) ? nombre(o, champ) : (mh_interne_nombre){0};
}

static mh_interne_trois trois(const json_t *o, const char *champ)
{
	const json_t *v = lire(o, champ);
	return json_is_null(v) ? MH_ITN_INCONNU : json_is_true(v) ? MH_ITN_OUI : MH_ITN_NON;
}

static mh_interne_mesures mesures_de(const json_t *m)
{
	return (mh_interne_mesures){
		.source_ouverte = trois(m, "source_ouverte"),
		.connexions_1h = nombre(m, "connexions_1h"),
		.reception = mh_interne_reception_de(json_string_value(lire(m, "reception")),
						     json_object_get(m, "recues") ? entier(m, "recues", 0) : 1, en_plus(m, "etat_s")),
		.reception_s = nombre(m, "reception_s"),
		.decalage_ms = nombre(m, "decalage_ms"),
		.telemetrie_s = nombre(m, "telemetrie_s"),
		.octet_s = nombre(m, "octet_s"),
		.marche_s = nombre(m, "marche_s"),
		.sortie = trois(m, "sortie"),
		.latence_ms = nombre(m, "latence_ms"),
		.latence_24h_ms = nombre(m, "latence_24h_ms"),
		.crc_pm = nombre(m, "crc_pm"),
		.trous_pm = nombre(m, "trous_pm"),
		.sats = nombre(m, "sats"),
		.sats_24h = nombre(m, "sats_24h"),
		.solutions = nombre(m, "solutions"),
		.ecart_h_mm = nombre(m, "ecart_h_mm"),
		.ecart_v_mm = nombre(m, "ecart_v_mm"),
		.part_pm = nombre(m, "part_pm"),
		.ecart_1005_mm = nombre(m, "ecart_1005_mm"),
		.changee_s = nombre(m, "changee_s"),
		.coupure_debut_s = nombre(m, "coupure_debut_s"),
		.coupure_fin_s = nombre(m, "coupure_fin_s"),
		.contact_s = en_plus(m, "contact_s"),
		.crc_monte = json_is_true(json_object_get(m, "crc_monte")),
		.premiere_s = en_plus(m, "premiere_s"),
	};
}

static json_t *numeros(const mh_interne_alerte *a, const size_t *rangs, size_t n)
{
	json_t *l = json_array();
	for (size_t i = 0; i < n; i++)
		json_array_append_new(l, json_integer(a[rangs[i]].id));
	return l;
}

static json_t *passer(const json_t *cas, bool par_base)
{
	const json_t *alertes = lire(cas, "alertes"), *groupes = lire(cas, "bases"), *g, *x;
	size_t n = json_array_size(alertes), nb = 0, i, j;
	json_array_foreach(groupes, i, g)
		nb += json_array_size(lire(g, "noms"));
	mh_interne_alerte *a = calloc(n + 1, sizeof *a);
	mh_interne_base *b = calloc(nb + 1, sizeof *b);
	mh_interne_mesures *m = calloc(nb + 1, sizeof *m);
	if (!a || !b || !m)
		exit(3);
	nb = 0;
	json_array_foreach(groupes, i, g) {
		const json_t *mes = lire(g, "mesures");
		json_array_foreach(lire(g, "noms"), j, x) {
			mh_interne_faits_base f;
			m[nb] = mesures_de(mes);
			b[nb] = (mh_interne_base){.nom = json_string_value(x),
						  .etat = mh_interne_etat_de(json_string_value(lire(mes, "etat"))),
						  .vue_s = entier(mes, "vue_s", MH_ITN_JAMAIS)};
			mh_interne_faits_de_base(&b[nb], &m[nb], &f);
			b[nb++].position_bonne = f.v[MH_ITN_B_POSITION] == MH_ITN_NON;
		}
	}
	json_array_foreach(alertes, i, x)
		a[i] = (mh_interne_alerte){.id = entier(x, "id", 0),
					   .cle = json_string_value(lire(x, "cle")),
					   .niveau = json_string_value(lire(x, "niveau")),
					   .base = json_string_value(lire(x, "base")),
					   .ouverte_s = -entier(x, "ouverte_s", 0),
					   .fermee_s = json_is_null(lire(x, "fermee_s")) ? MH_ITN_ABSENT
											 : -entier(x, "fermee_s", 0),
					   .donnees = lire(x, "donnees")};
	mh_interne_hub hub = {.bases_suivies = (uint32_t)entier(lire(cas, "reseau"), "bases_suivies", 0),
			      .demarre_s = entier(lire(cas, "hub"), "demarre_s", MH_ITN_ABSENT)};
	mh_interne_dossiers d;
	if (mh_interne_ranger(a, n, b, nb, &hub, &d) != 0)
		exit(3);
	const json_t *h = lire(cas, "hub");
	mh_interne_mesures_hub mh = {.qc_s = nombre(h, "qc_s"),
				     .agent_s = nombre(h, "agent_s"),
				     .horloge_ok = trois(h, "horloge_ok"),
				     .decalage_commun = trois(h, "decalage_commun"),
				     .surveillance = json_is_true(lire(h, "surveillance")),
				     .ssr_suivi = json_is_true(lire(h, "ssr_suivi"))};
	const mh_interne_entree e = {.a = a, .n = n, .b = b, .m = m, .nb = nb, .hub = &hub, .mh = &mh, .d = &d};
	mh_interne_causes c;
	if (mh_interne_chercher(&e, &c) != 0)
		exit(3);
	json_t *l = json_array(), *r;
	if (par_base) {
		for (i = 0; i < nb; i++)
			json_array_append_new(l, mh_interne_base_json(&e, &c, i, false));
		r = l;
		goto fin;
	}
	size_t montres = 0;
	for (i = 0; i < d.n; i++) {
		const mh_interne_dossier *v = &d.v[i];
		json_t *noms = json_array();
		for (j = 0; j < v->n_bases; j++)
			json_array_append_new(noms, json_string(v->bases[j]));
		montres += v->montre;
		json_t *dossier = json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:b, s:o, s:o}", "etat", v->revenu ? "revenu" : "ouvert",
				     "sorte", mh_interne_sorte_str(v->sorte), "famille", mh_interne_famille_str(v->famille),
				     "classe", mh_interne_classe_str(v->classe), "niveau", mh_interne_niveau_str(v->niveau),
				     "devant", mh_interne_devant_str(v->devant), "montre", v->montre, "alertes",
				     numeros(a, v->alertes, v->n_alertes), "bases", noms);
		json_object_update_new(dossier, mh_interne_cause_json(&c.dossiers[i], false));
		json_array_append_new(l, dossier);
	}
	json_t *constats = json_array(), *fh = json_object(), *fb = json_object();
	for (i = 0; i < c.n_sans_alerte; i++) {
		json_t *x2 = mh_interne_cause_json(&c.sans_alerte[i].cause, false);
		json_object_set_new(x2, "n_bases", json_integer((json_int_t)c.sans_alerte[i].bases));
		json_array_append_new(constats, x2);
	}
	for (i = 0; i < MH_ITN_H_FAITS; i++)
		json_object_set_new(fh, mh_interne_fait_hub_str((mh_interne_fait_hub)i), json_string(mh_interne_trois_str(c.hub.v[i])));
	for (i = 0; i < nb; i++) {
		json_t *f = json_object();
		for (j = 0; j < MH_ITN_B_FAITS; j++)
			json_object_set_new(f, mh_interne_fait_base_str((mh_interne_fait_base)j),
					    json_string(mh_interne_trois_str(c.faits[i].v[j])));
		json_object_set_new(fb, b[i].nom, f);
	}
	r = json_pack("{s:o, s:o, s:o, s:o, s:o, s:I, s:I, s:I}", "constats", constats, "indices_hub", fh, "indices_bases", fb,
		      "dossiers", l, "rien_a_faire", numeros(a, d.rien, d.n_rien),
			      "nombre_dossiers", (json_int_t)d.n_ouverts, "nombre_affiches", (json_int_t)montres, "proches",
			      (json_int_t)d.proches);
fin:
	mh_interne_causes_free(&c);
	mh_interne_dossiers_free(&d);
	free(m);
	free(a);
	free(b);
	return r;
}

static void table(void)
{
	static const char *const VIES[MH_ITN_VIES] = {"", "journal", "reste"};
	size_t n;
	const mh_interne_regle *r = mh_interne_regles(&n);
	for (size_t i = 0; i < n; i++)
		printf("%s\t%s\t%s\t%s\n", r[i].forme, mh_interne_famille_str(r[i].famille), mh_interne_classe_str(r[i].classe),
		       VIES[r[i].vie]);
}

static void cles(void)
{
	char l[1024];
	while (fgets(l, sizeof l, stdin)) {
		l[strcspn(l, "\n")] = '\0';
		const mh_interne_regle *r = mh_interne_regle_de(l);
		printf("%s\t%s\t%s\n", mh_interne_regle_connue(r) ? "connue" : "inconnue", r->forme,
		       mh_interne_famille_str(r->famille));
	}
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--table")) {
		table();
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "--cles")) {
		cles();
		return 0;
	}
	bool par_base = argc == 3 && !strcmp(argv[1], "--base");
	if (argc != 2 && !par_base) {
		fprintf(stderr, "emploi : mh-interne-essai CAS.json | --base CAS.json | --table | --cles\n");
		return 2;
	}
	json_error_t e;
	json_t *doc = json_load_file(argv[argc - 1], 0, &e), *out = json_object();
	if (!doc) {
		fprintf(stderr, "%s : %s\n", argv[argc - 1], e.text);
		return 2;
	}
	const json_t *cas;
	size_t i;
	json_array_foreach(lire(doc, "cas"), i, cas)
		json_object_set_new(out, json_string_value(lire(cas, "nom")), passer(cas, par_base));
	int rc = json_dumpf(out, stdout, JSON_COMPACT | JSON_ENSURE_ASCII) == 0 ? 0 : 3;
	json_decref(out);
	json_decref(doc);
	return rc;
}
