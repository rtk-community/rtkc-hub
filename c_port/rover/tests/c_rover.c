/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Contrôles propres au C du port d'espace-rover (lot D) : JSON (clés rangées, remplacement,
 * profondeur), grilles embarquées, entrées vides ou nulles. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "rover/rl_releve.h"
#include "rover/rv_json.h"

static void json_checks(void)
{
    rj o = rj_obj();
    rj_set(&o, "b", rj_u64(1));
    rj_set(&o, "a", rj_i64(-2));
    rj_set(&o, "ab", rj_f64(NAN));
    rj_set(&o, "b", rj_str("x"));
    size_t n;
    char *s = rj_to_string(&o, &n);
    C_CHECK(strcmp(s, "{\"a\":-2,\"ab\":null,\"b\":\"x\"}") == 0, "json : clés rangées, remplacement, NaN → null");
    free(s);
    C_CHECK(rj_remove(&o, "ab", 2) && !rj_remove(&o, "zz", 2) && o.o.n == 2, "json : retrait");
    rj c = rj_clone(&o);
    C_CHECK(rj_eq(&c, &o), "json : copie égale");
    rj_free(&c);
    rj_free(&o);
    rj_free(&o);
    ge_ds e = {0};
    rj v;
    C_CHECK(!rj_parse(nullptr, 0, &v, &e) && e.s && strstr(e.s, "EOF while parsing a value at line 1 column 0"),
            "json : texte vide");
    ge_ds_free(&e);
    C_CHECK(rj_parse("\"\\u0000\"", 8, &v, nullptr) && v.k == RJ_STR && v.s.n == 1 && v.s.p[0] == 0,
            "json : NUL dans une chaîne");
    rj_free(&v);
    C_CHECK(!rj_parse("\xff", 1, &v, nullptr), "json : octet invalide");
    C_CHECK(rj_is_null(rj_get(nullptr, "a")) && rj_is_null(rj_get(&v, "a")), "json : index sur null");
}

static void releve_checks(void)
{
    C_CHECK(rl_raf20()->cols == 421 && rl_raf20()->rows == 381, "grille RAF20 embarquée");
    C_CHECK(rl_rac23()->cols >= 2, "grille RAC23 embarquée");
    rl_projection p;
    C_CHECK(!rl_projection_parse("", 0, &p), "projection : vide");
    rl_pco pco;
    C_CHECK(!rl_pco_antex("", 0, "", 0, "", 0, "", 0, &pco), "antex : vide");
    rl_moyenne m;
    C_CHECK(!rl_moyenne_de(nullptr, 0, 0, &(rl_regles){0}, &m), "moyenne : aucune époque");
    size_t n;
    char *r = rl_call("", 0, &n);
    C_CHECK(strstr(r, "\"ok\":false") != nullptr, "api : requête vide");
    free(r);
}

void run_c_specific(void)
{
    json_checks();
    releve_checks();
}
