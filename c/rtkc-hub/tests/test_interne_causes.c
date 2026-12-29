/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub, faits et causes (src/interne_faits.c, src/interne_causes.c) :
 *  - chaque fait à sa borne exacte, d'un côté et de l'autre ;
 *  - une base muette : ce que la Station a dit, quand elle l'a dit, et « je ne peux pas trancher » sinon ;
 *  - deux indices qui se contredisent ne donnent aucune cause ;
 *  - la même cause pour la base et pour son dossier ; muette avant l'arrêt du hub, ce n'est pas son démarrage ;
 *  - une base d'un autre caster, en quarantaine ou archivée n'est pas une Station en panne ; coupure trop courte ;
 *  - la fiche : base lente entre deux corrections, première mesure en cours, réception confirmée malgré un ancien relevé ;
 *  - ce que le propriétaire d'une base ne doit pas lire ; mémoire refusée ;
 *  - 100 000 tirages au hasard (ou le nombre donné en argument) : tests/interne_causes_invariants.h, et la même
 *    réponse quand les alertes et les bases arrivent dans un autre ordre.
 * Les cas de réglage sont jugés par tools/essai_interne_moteur.py. Lancé par make check-interne (ASan/UBSan) et make
 * valgrind-interne.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "interne_causes.h"
#include "interne_causes_invariants.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                        \
	do {                                                                               \
		checks++;                                                                  \
		if (!(cond)) {                                                             \
			failures++;                                                        \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond); \
		}                                                                          \
	} while (0)

/* Refuse la énième demande de mémoire ; négatif : aucune. */
static int avant_refus = -1;
void *__real_calloc(size_t n, size_t t);
void *__wrap_calloc(size_t n, size_t t);
void *__wrap_calloc(size_t n, size_t t)
{
	if (avant_refus == 0) {
		avant_refus = -1;
		return nullptr;
	}
	if (avant_refus > 0)
		avant_refus--;
	return __real_calloc(n, t);
}

/* ---- une scène ---- */

enum { MAX = 40 };

typedef struct {
	mh_interne_alerte a[MAX];
	mh_interne_base b[MAX];
	mh_interne_mesures m[MAX];
	char cles[MAX][64];
	json_t *j[MAX];
	size_t n, nb;
	mh_interne_hub h;
	mh_interne_mesures_hub mh;
	mh_interne_dossiers d;
	mh_interne_causes c;
} scene;

static scene S;

static mh_interne_nombre n_(int64_t v)
{
	return (mh_interne_nombre){true, v};
}

static void neuve(uint32_t suivies)
{
	for (size_t i = 0; i < S.n; i++)
		json_decref(S.j[i]);
	mh_interne_causes_free(&S.c);
	mh_interne_dossiers_free(&S.d);
	memset(&S, 0, sizeof S);
	S.h = (mh_interne_hub){.bases_suivies = suivies, .demarre_s = 800000};
	S.mh = (mh_interne_mesures_hub){.qc_s = n_(3), .agent_s = n_(20), .horloge_ok = MH_ITN_OUI, .decalage_commun = MH_ITN_NON,
					.surveillance = true};
}

/* Une base qui va bien : le caster la reçoit, le contrôle qualité aussi, sa Station rend compte. */
static mh_interne_mesures *saine(const char *nom)
{
	S.b[S.nb] = (mh_interne_base){.nom = nom, .etat = MH_ITN_E_ACTIVE, .vue_s = 3};
	S.m[S.nb] = (mh_interne_mesures){.source_ouverte = MH_ITN_OUI, .connexions_1h = n_(0), .reception = MH_ITN_R_OK,
					 .reception_s = n_(4), .decalage_ms = n_(300), .telemetrie_s = n_(20), .octet_s = n_(1),
					 .marche_s = n_(900000), .sortie = MH_ITN_OUI, .latence_ms = n_(250), .latence_24h_ms = n_(240),
					 .crc_pm = n_(0), .trous_pm = n_(1), .sats = n_(30), .sats_24h = n_(31), .ecart_1005_mm = n_(4)};
	return &S.m[S.nb++];
}

/* La même, que le caster ne reçoit plus depuis `s` ; la Station a rendu compte il y a `tele`, ou jamais (négatif). */
static mh_interne_mesures *muette(const char *nom, int64_t s, int64_t tele)
{
	mh_interne_mesures *m = saine(nom);
	S.b[S.nb - 1].vue_s = s;
	*m = (mh_interne_mesures){.source_ouverte = MH_ITN_NON, .connexions_1h = n_(0), .reception = MH_ITN_R_SILENCE,
				  .reception_s = n_(s), .telemetrie_s = tele < 0 ? (mh_interne_nombre){0} : n_(tele),
				  .octet_s = n_(1), .sortie = MH_ITN_NON};
	return m;
}

static mh_interne_alerte *al(const char *cle, const char *base, int64_t age)
{
	size_t i = S.n++, l = strlen(cle);
	snprintf(S.cles[i], sizeof S.cles[i], "%.*s%s", (int)(l - (cle[l - 1] == '*')), cle, cle[l - 1] == '*' ? base : "");
	S.a[i] = (mh_interne_alerte){.id = (int64_t)i + 1, .cle = S.cles[i], .niveau = "warning", .base = base, .ouverte_s = age,
				     .fermee_s = MH_ITN_ABSENT};
	return &S.a[i];
}

static mh_interne_entree entree(void)
{
	return (mh_interne_entree){.a = S.a, .n = S.n, .b = S.b, .m = S.m, .nb = S.nb, .hub = &S.h, .mh = &S.mh, .d = &S.d};
}

static void chercher(void)
{
	mh_interne_causes_free(&S.c);
	mh_interne_dossiers_free(&S.d);
	mh_interne_entree e = entree();
	CHECK(mh_interne_ranger(S.a, S.n, S.b, S.nb, &S.h, &S.d) == 0);
	CHECK(mh_interne_chercher(&e, &S.c) == 0);
	const char *faute = inv_causes(&e, &S.c);
	if (faute)
		fprintf(stderr, "toujours vrai : %s\n", faute);
	CHECK(!faute);
}

/* La cause de la seule base de la scène, vue par ses mesures. */
static const mh_interne_cause *seule(void)
{
	chercher();
	return &S.c.seules[0];
}

static bool dit(const mh_interne_cause *c, mh_interne_quoi q, mh_interne_certitude cert)
{
	return c->quoi == q && c->certitude == cert;
}

static bool manque(const mh_interne_cause *c, mh_interne_manque m)
{
	for (size_t i = 0; i < c->n_manques; i++)
		if (c->manques[i] == m)
			return true;
	return false;
}

static mh_interne_trois fait(const mh_interne_base *b, const mh_interne_mesures *m, mh_interne_fait_base q)
{
	mh_interne_faits_base f;
	mh_interne_faits_de_base(b, m, &f);
	return f.v[q];
}

/* ---- faits ---- */

static void essai_bornes(void)
{
	neuve(4);
	mh_interne_mesures *m = saine("A");
	const mh_interne_base *b = &S.b[0];
#define BORNE(champ, valeur, q, attendu)                      \
	do {                                                  \
		mh_interne_mesures x = *m;                    \
		x.champ = n_(valeur);                         \
		CHECK(fait(b, &x, MH_ITN_B_##q) == attendu); \
	} while (0)
	BORNE(reception_s, 24, RECEPTION, MH_ITN_OUI);
	BORNE(reception_s, 25, RECEPTION, MH_ITN_INCONNU);
	BORNE(telemetrie_s, 179, TELEMETRIE, MH_ITN_OUI);
	BORNE(telemetrie_s, 180, TELEMETRIE, MH_ITN_NON);
	BORNE(octet_s, 29, RECEPTEUR, MH_ITN_OUI);
	BORNE(octet_s, 30, RECEPTEUR, MH_ITN_NON);
	BORNE(connexions_1h, 3, RECONNEXIONS, MH_ITN_NON);
	BORNE(connexions_1h, 4, RECONNEXIONS, MH_ITN_OUI);
	BORNE(latence_ms, 720, LATENCE, MH_ITN_NON); /* trois fois l'habitude, pas plus */
	BORNE(latence_ms, 721, LATENCE, MH_ITN_OUI);
	BORNE(crc_pm, 9, TRAMES, MH_ITN_NON);
	BORNE(crc_pm, 10, TRAMES, MH_ITN_OUI);
	BORNE(trous_pm, 199, TROUS, MH_ITN_NON);
	BORNE(trous_pm, 200, TROUS, MH_ITN_OUI);
	BORNE(ecart_1005_mm, 500, POSITION_DITE, MH_ITN_NON);
	BORNE(ecart_1005_mm, 501, POSITION_DITE, MH_ITN_OUI);
	BORNE(decalage_ms, -1500, DATE, MH_ITN_NON);
	BORNE(decalage_ms, -1501, DATE, MH_ITN_OUI);
	BORNE(decalage_ms, 3000, DATE, MH_ITN_NON);
	BORNE(decalage_ms, 3001, DATE, MH_ITN_OUI);
	BORNE(changee_s, 86399, CHANGEE, MH_ITN_OUI);
	BORNE(changee_s, 86400, CHANGEE, MH_ITN_NON);
	BORNE(sats, INT64_MIN, SATELLITES, MH_ITN_OUI);
	BORNE(latence_24h_ms, INT64_MAX, LATENCE, MH_ITN_NON);
#undef BORNE
	m->sats_24h = n_(30);
	m->sats = n_(18);
	CHECK(fait(b, m, MH_ITN_B_SATELLITES) == MH_ITN_NON); /* 60 % tout juste */
	m->sats = n_(17);
	CHECK(fait(b, m, MH_ITN_B_SATELLITES) == MH_ITN_OUI);
	m->sats_24h = n_(7);
	m->sats = n_(1);
	CHECK(fait(b, m, MH_ITN_B_SATELLITES) == MH_ITN_INCONNU);
	/* Une latence sans habitude connue : seul le plafond de 2 s compte. */
	m->latence_24h_ms = (mh_interne_nombre){0};
	m->latence_ms = n_(2000);
	CHECK(fait(b, m, MH_ITN_B_LATENCE) == MH_ITN_NON);
	m->latence_ms = n_(2001);
	CHECK(fait(b, m, MH_ITN_B_LATENCE) == MH_ITN_OUI);
	/* Position : l'écart et la part des solutions doivent dire la même chose. */
	static const struct {
		int64_t n, h, v, part;
		mh_interne_trois r;
	} P[] = {{2, 90, 0, 1000, MH_ITN_INCONNU}, {3, 51, 0, 800, MH_ITN_OUI},	 {3, 0, -51, 800, MH_ITN_OUI},
		 {3, 50, -50, 799, MH_ITN_NON},	   {3, 51, 0, 799, MH_ITN_INCONNU}, {3, 50, 0, 800, MH_ITN_INCONNU},
		 {3, 0, INT64_MIN, 1000, MH_ITN_OUI}};
	for (size_t i = 0; i < sizeof P / sizeof *P; i++) {
		m->solutions = n_(P[i].n);
		m->ecart_h_mm = n_(P[i].h);
		m->ecart_v_mm = n_(P[i].v);
		m->part_pm = n_(P[i].part);
		CHECK(fait(b, m, MH_ITN_B_POSITION) == P[i].r);
	}
	/* Un compte rendu parti avant la coupure ne dit rien de l'état présent ; un ancien dit qu'elle s'est tue. */
	neuve(4);
	m = muette("A", 100, 99);
	CHECK(fait(&S.b[0], m, MH_ITN_B_TELEMETRIE) == MH_ITN_OUI);
	m->telemetrie_s = n_(100);
	CHECK(fait(&S.b[0], m, MH_ITN_B_TELEMETRIE) == MH_ITN_INCONNU);
	m->telemetrie_s = n_(180);
	CHECK(fait(&S.b[0], m, MH_ITN_B_TELEMETRIE) == MH_ITN_NON);
	/* Un état que le hub ne connaît pas, ou « ok » sans correction reçue, n'est pas « ok ». */
	CHECK(mh_interne_reception_de("ok", 0, (mh_interne_nombre){0}) == MH_ITN_R_INCONNU && mh_interne_reception_de("ok", 1, (mh_interne_nombre){0}) == MH_ITN_R_OK);
	CHECK(mh_interne_reception_de("zorglub", 5, (mh_interne_nombre){0}) == MH_ITN_R_INCONNU && mh_interne_reception_de(nullptr, 5, (mh_interne_nombre){0}) == MH_ITN_R_INCONNU);
	CHECK(mh_interne_reception_de("horloge", 0, (mh_interne_nombre){0}) == MH_ITN_R_HORLOGE && mh_interne_reception_de("fige", 0, (mh_interne_nombre){0}) == MH_ITN_R_FIGE);
}

/* ---- une base muette ---- */

static void essai_muette(void)
{
	neuve(10);
	muette("A", 400, 430);
	CHECK(dit(seule(), MH_ITN_Q_STATION, MH_ITN_CERT_TRES_PROBABLE) && manque(seule(), MH_ITN_M_SUR_PLACE));
	/* Les comptes rendus s'étaient arrêtés bien avant : ils ne disent rien de cette coupure. */
	S.m[0].telemetrie_s = n_(400 + 600);
	CHECK(dit(seule(), MH_ITN_Q_STATION, MH_ITN_CERT_TRES_PROBABLE));
	S.m[0].telemetrie_s = n_(400 + 601);
	CHECK(dit(seule(), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE) && manque(seule(), MH_ITN_M_TELEMETRIE));
	/* Ou bien après : la Station marchait encore quand les corrections se sont arrêtées. */
	S.b[0].vue_s = 9000;
	S.m[0].telemetrie_s = n_(9000 - 601);
	CHECK(dit(seule(), MH_ITN_Q_STATION, MH_ITN_CERT_POSSIBLE) && inv_a_preuve(seule(), MH_ITN_PR_TELEMETRIE_ENSUITE));
	/* Pas de compte rendu du tout, ou le dernier d'avant la coupure. */
	S.m[0].telemetrie_s = (mh_interne_nombre){0};
	CHECK(dit(seule(), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE) && manque(seule(), MH_ITN_M_TELEMETRIE));
	S.b[0].vue_s = 100;
	S.m[0].telemetrie_s = n_(110);
	CHECK(dit(seule(), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE) && manque(seule(), MH_ITN_M_TELEMETRIE_VIEILLE));
	/* La Station marche : son récepteur parle, ou non, ou on ne sait pas. */
	S.b[0].vue_s = 400;
	S.m[0].telemetrie_s = n_(20);
	CHECK(dit(seule(), MH_ITN_Q_SORTIE, MH_ITN_CERT_TRES_PROBABLE) && inv_a_preuve(seule(), MH_ITN_PR_SORTIE_COUPEE));
	S.m[0].sortie = MH_ITN_OUI;
	CHECK(inv_a_preuve(seule(), MH_ITN_PR_SORTIE_AILLEURS));
	S.m[0].octet_s = (mh_interne_nombre){0};
	CHECK(dit(seule(), MH_ITN_Q_SORTIE, MH_ITN_CERT_POSSIBLE) && manque(seule(), MH_ITN_M_RECEPTEUR));
	S.m[0].octet_s = n_(410);
	CHECK(dit(seule(), MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_TRES_PROBABLE));
	/* Aucun compte rendu, mais la Station a joint le hub après la coupure. */
	S.m[0].telemetrie_s = S.m[0].octet_s = (mh_interne_nombre){0};
	S.m[0].contact_s = n_(29);
	CHECK(dit(seule(), MH_ITN_Q_SORTIE, MH_ITN_CERT_POSSIBLE) && inv_a_preuve(seule(), MH_ITN_PR_CONTACT));
	S.m[0].contact_s = n_(180);
	CHECK(dit(seule(), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	S.m[0].contact_s = n_(29);
	S.b[0].vue_s = 29; /* le contact est d'avant la coupure */
	CHECK(dit(seule(), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	/* Coupures répétées avant le silence. */
	S.m[0].contact_s = (mh_interne_nombre){0};
	S.m[0].connexions_1h = n_(4);
	CHECK(dit(seule(), MH_ITN_Q_LIAISON, MH_ITN_CERT_POSSIBLE));
	/* Jamais branchée : ce n'est pas une panne. */
	S.b[0].vue_s = MH_ITN_JAMAIS;
	CHECK(dit(seule(), MH_ITN_Q_HORS_TABLE, MH_ITN_CERT_AUCUNE) && inv_a_preuve(seule(), MH_ITN_PR_JAMAIS_BRANCHEE));
}

/* Le caster ne répond plus : une base muette avant garde sa cause, sauf si elle émet peut-être de nouveau. */
static void essai_caster_muet(void)
{
	neuve(10);
	muette("A", 90000, 90020)->source_ouverte = MH_ITN_INCONNU;
	al("caster:down", nullptr, 300);
	al("base:silent:*", "A", 89900);
	chercher();
	CHECK(dit(&S.c.dossiers[0], MH_ITN_Q_CASTER, MH_ITN_CERT_TRES_PROBABLE) || dit(&S.c.dossiers[1], MH_ITN_Q_CASTER, MH_ITN_CERT_TRES_PROBABLE));
	mh_interne_entree e = entree();
	const mh_interne_cause *v[MH_ITN_CAUSES_BASE];
	CHECK(mh_interne_causes_de_base(&e, &S.c, 0, v, MH_ITN_CAUSES_BASE) == 1 && dit(v[0], MH_ITN_Q_STATION, MH_ITN_CERT_TRES_PROBABLE));
	S.m[0].telemetrie_s = n_(20);
	chercher();
	CHECK(mh_interne_causes_de_base(&e, &S.c, 0, v, MH_ITN_CAUSES_BASE) == 1 && v[0]->quoi == MH_ITN_Q_INDECIDABLE && manque(v[0], MH_ITN_M_CASTER));
}

static void essai_plus_large(void)
{
	/* Muette avant l'arrêt du hub : ce n'est pas son démarrage. */
	neuve(10);
	muette("A", 700, -1);
	S.h.demarre_s = 100;
	CHECK(dit(seule(), MH_ITN_Q_HUB_REDEMARRE, MH_ITN_CERT_TRES_PROBABLE));
	mh_interne_point points[4];
	CHECK(mh_interne_constater(&S.b[0], &S.m[0], &S.c.faits[0], &S.h, &S.c.hub, points) == MH_ITN_K_DEMARRAGE);
	S.b[0].vue_s = 701;
	CHECK(seule()->quoi == MH_ITN_Q_INDECIDABLE);
	CHECK(mh_interne_constater(&S.b[0], &S.m[0], &S.c.faits[0], &S.h, &S.c.hub, points) == MH_ITN_K_SOURCE_ABSENTE && points[2] == MH_ITN_T_ARRET);
	S.b[0].vue_s = 700;
	S.h.demarre_s = 600;
	CHECK(seule()->quoi == MH_ITN_Q_INDECIDABLE);
	/* Deux bases sur six tombées ensemble, une troisième bien avant : la règle du hub, avant toute alerte. */
	neuve(6);
	muette("A", 50, 60);
	muette("B", 650, 660);
	muette("C", 5000, 5010);
	chercher();
	CHECK(dit(&S.c.seules[0], MH_ITN_Q_GROUPE, MH_ITN_CERT_TRES_PROBABLE) && dit(&S.c.seules[1], MH_ITN_Q_GROUPE, MH_ITN_CERT_TRES_PROBABLE));
	CHECK(dit(&S.c.seules[2], MH_ITN_Q_STATION, MH_ITN_CERT_TRES_PROBABLE));
	S.b[1].vue_s = 651;
	chercher();
	CHECK(S.c.seules[0].quoi != MH_ITN_Q_GROUPE);
	/* Le propriétaire d'une base ne lit pas combien d'autres sont tombées. */
	S.b[1].vue_s = 650;
	chercher();
	json_t *t = mh_interne_cause_json(&S.c.seules[0], false), *a_soi = mh_interne_cause_json(&S.c.seules[0], true);
	const json_t *p = json_array_get(json_object_get(t, "preuves"), 0), *q = json_array_get(json_object_get(a_soi, "preuves"), 0);
	CHECK(json_integer_value(json_object_get(p, "n")) == 2 && json_integer_value(json_object_get(p, "sur")) == 6);
	CHECK(json_integer_value(json_object_get(q, "n")) == -1 && json_integer_value(json_object_get(q, "sur")) == -1);
	json_decref(t);
	json_decref(a_soi);
}

/* Le hub a retiré la base du caster : sa Station, qui rend encore compte, n'y est pour rien. */
static void essai_retiree(void)
{
	static const struct {
		mh_interne_etat etat;
		bool retiree;
		mh_interne_preuve preuve;
	} E[] = {{MH_ITN_E_VALIDATION, false, 0}, {MH_ITN_E_ACTIVE, false, 0}, {MH_ITN_E_DEGRADEE, false, 0},
		 {MH_ITN_E_QUARANTAINE, true, MH_ITN_PR_QUARANTAINE}, {MH_ITN_E_ARCHIVEE, true, MH_ITN_PR_ARCHIVEE}};
	for (size_t i = 0; i < sizeof E / sizeof *E; i++) {
		neuve(10);
		muette("A", 900, 20);
		S.b[0].etat = E[i].etat;
		const mh_interne_cause *c = seule();
		if (E[i].retiree)
			CHECK(dit(c, MH_ITN_Q_HORS_TABLE, MH_ITN_CERT_AUCUNE) && c->preuves[0].code == E[i].preuve && !c->n_manques);
		else
			CHECK(dit(c, MH_ITN_Q_SORTIE, MH_ITN_CERT_TRES_PROBABLE));
		/* La même par son alerte, et une seule fois sur sa fiche. */
		al("base:silent:*", "A", 840);
		chercher();
		mh_interne_entree e = entree();
		const mh_interne_cause *v[MH_ITN_CAUSES_BASE];
		CHECK(S.c.dossiers[0].quoi == S.c.seules[0].quoi && S.c.dossiers[0].preuves[0].code == S.c.seules[0].preuves[0].code);
		CHECK(mh_interne_causes_de_base(&e, &S.c, 0, v, MH_ITN_CAUSES_BASE) == 1);
		/* Encore reçue : ses mesures parlent. */
		S.m[0].source_ouverte = MH_ITN_OUI;
		CHECK(!inv_a_preuve(seule(), MH_ITN_PR_QUARANTAINE) && !inv_a_preuve(seule(), MH_ITN_PR_ARCHIVEE));
	}
	/* Le caster injoignable, ou d'autres bases tombées : elle n'en reviendrait pas pour autant. */
	neuve(3);
	muette("A", 900, 20)->source_ouverte = MH_ITN_INCONNU;
	S.b[0].etat = MH_ITN_E_QUARANTAINE;
	al("caster:down", nullptr, 300);
	CHECK(seule()->preuves[0].code == MH_ITN_PR_QUARANTAINE);
	neuve(4);
	muette("A", 900, -1);
	muette("B", 910, -1);
	S.b[1].etat = MH_ITN_E_QUARANTAINE;
	chercher();
	CHECK(S.c.hub.groupe == 1 && S.c.seules[0].quoi == MH_ITN_Q_INDECIDABLE);
}

/* Ce que la fiche dit de la seule base de la scène. */
static mh_interne_constat constat(mh_interne_point t[4])
{
	chercher();
	return mh_interne_constater(&S.b[0], &S.m[0], &S.c.faits[0], &S.h, &S.c.hub, t);
}

static void essai_fiche(void)
{
	mh_interne_point t[4];
	/* Une base lente et saine reste verte entre deux corrections ; trop tôt, rien n'est dit. */
	CHECK(mh_interne_reception_de("attente", 0, n_(75)) == MH_ITN_R_ATTENTE && mh_interne_reception_de("attente", 0, n_(76)) == MH_ITN_R_OK);
	CHECK(mh_interne_reception_de("attente", 0, (mh_interne_nombre){0}) == MH_ITN_R_ATTENTE);
	CHECK(mh_interne_reception_de("mesure", 0, n_(900)) == MH_ITN_R_MESURE && mh_interne_reception_de("ok", 0, n_(900)) == MH_ITN_R_INCONNU);
	/* Une base neuve, jamais mesurée : trois minutes avant de renvoyer au contrôle qualité. */
	neuve(9);
	mh_interne_mesures *m = saine("A");
	m->reception = MH_ITN_R_INCONNU;
	m->reception_s = (mh_interne_nombre){0};
	m->premiere_s = n_(179);
	CHECK(constat(t) == MH_ITN_K_PREMIERE && t[2] == MH_ITN_T_OK && t[3] == MH_ITN_T_INCONNU && !S.c.seules[0].quoi);
	m->premiere_s = n_(180);
	CHECK(constat(t) == MH_ITN_K_NON_LUE);
	m->premiere_s = (mh_interne_nombre){0};
	CHECK(constat(t) == MH_ITN_K_NON_LUE);
	/* Le hub vient de démarrer : la dernière mesure, d'avant l'arrêt, est trop vieille. */
	m->reception = MH_ITN_R_OK;
	m->reception_s = n_(400);
	S.h.demarre_s = 179;
	CHECK(constat(t) == MH_ITN_K_PREMIERE);
	S.h.demarre_s = 180;
	CHECK(constat(t) == MH_ITN_K_NON_LUE);
	/* Le hub vient de démarrer, et a déjà reçu ces corrections : dire d'attendre serait faux. */
	S.h.demarre_s = 60;
	S.b[0].vue_s = 100;
	m->reception_s = n_(3);
	m->crc_monte = true;
	m->source_ouverte = MH_ITN_INCONNU;
	CHECK(constat(t) == MH_ITN_K_CRC && t[3] == MH_ITN_T_OK);
	m->source_ouverte = MH_ITN_NON;
	CHECK(constat(t) == MH_ITN_K_SOURCE_ABSENTE);
	/* La Station disait son récepteur muet ; depuis, le hub reçoit bien ses corrections. */
	static const struct {
		mh_interne_reception r;
		mh_interne_trois source;
		mh_interne_constat k;
	} E[] = {{MH_ITN_R_OK, MH_ITN_OUI, MH_ITN_K_OK}, {MH_ITN_R_IRREGULIER, MH_ITN_OUI, MH_ITN_K_IRREGULIER},
		 {MH_ITN_R_OK, MH_ITN_INCONNU, MH_ITN_K_RECEPTEUR_MUET}, {MH_ITN_R_OK, MH_ITN_NON, MH_ITN_K_RECEPTEUR_MUET},
		 {MH_ITN_R_SILENCE, MH_ITN_OUI, MH_ITN_K_RECEPTEUR_MUET}, {MH_ITN_R_ATTENTE, MH_ITN_OUI, MH_ITN_K_RECEPTEUR_MUET}};
	neuve(9);
	m = saine("A");
	m->octet_s = n_(40);
	m->telemetrie_s = n_(150);
	for (size_t i = 0; i < sizeof E / sizeof *E; i++) {
		m->reception = E[i].r;
		m->source_ouverte = E[i].source;
		S.b[0].vue_s = E[i].source == MH_ITN_NON ? 900 : 3;
		CHECK(constat(t) == E[i].k && t[0] == (E[i].k == MH_ITN_K_RECEPTEUR_MUET ? MH_ITN_T_ARRET : MH_ITN_T_INCONNU));
	}
}

/* Des bases d'un autre caster : quand il tombe, elles se taisent ensemble, et aucune Station n'est à voir. */
static void essai_relayee(void)
{
	static const char *const P[] = {"P0", "P1", "P2", "P3", "P4", "P5"}, *const L[] = {"L0", "L1", "L2"};
	for (int alertes = 0; alertes < 2; alertes++) { /* avant, puis après les alertes du contrôle qualité */
		neuve(9);
		S.h.relayees = 6;
		for (size_t i = 0; i < 6; i++) {
			muette(P[i], 900 + (int64_t)i, -1);
			S.b[i].relayee = true;
			if (alertes)
				al("qc:unreachable:*", P[i], 800);
		}
		for (size_t i = 0; i < 3; i++)
			saine(L[i]);
		chercher();
		CHECK(S.c.hub.v[MH_ITN_H_GROUPE] == MH_ITN_NON);
		mh_interne_entree e = entree();
		for (size_t i = 0; i < 6; i++) {
			const mh_interne_cause *v[MH_ITN_CAUSES_BASE];
			CHECK(mh_interne_causes_de_base(&e, &S.c, i, v, MH_ITN_CAUSES_BASE) == 1);
			CHECK(dit(v[0], MH_ITN_Q_HORS_TABLE, MH_ITN_CERT_AUCUNE) && v[0]->preuves[0].code == MH_ITN_PR_RELAYEE &&
			      inv_a_preuve(v[0], MH_ITN_PR_SOURCE_ABSENTE) && !v[0]->n_manques);
		}
	}
	/* Deux des trois bases du hub tombent : une panne de groupe, comptée parmi les siennes seulement. */
	for (size_t i = 6; i < 8; i++) {
		S.m[i].source_ouverte = MH_ITN_NON;
		S.b[i].vue_s = 700;
		S.m[i].telemetrie_s = n_(710); /* la Station s'est tue aussi */
	}
	chercher();
	CHECK(dit(&S.c.seules[6], MH_ITN_Q_GROUPE, MH_ITN_CERT_TRES_PROBABLE) && S.c.seules[6].preuves[0].n == 2 && S.c.seules[6].preuves[0].sur == 3);
	CHECK(S.c.seules[0].preuves[0].code == MH_ITN_PR_RELAYEE);
	/* Le caster de ce hub, lui, les prive toutes. */
	neuve(2);
	muette("P0", 100, -1)->source_ouverte = MH_ITN_INCONNU;
	S.b[0].relayee = true;
	al("caster:down", nullptr, 100);
	CHECK(dit(seule(), MH_ITN_Q_CASTER, MH_ITN_CERT_TRES_PROBABLE));
	/* Jamais vue : ce n'est pas une Station à appairer. */
	neuve(2);
	muette("P0", MH_ITN_JAMAIS, -1);
	S.b[0].relayee = true;
	CHECK(seule()->preuves[0].code == MH_ITN_PR_RELAYEE && !inv_a_preuve(seule(), MH_ITN_PR_JAMAIS_BRANCHEE));
	/* Reçue, mais mal ; et sa position, que le hub mesure sans sa Station. */
	neuve(2);
	mh_interne_mesures *m = saine("P0");
	S.b[0].relayee = true;
	m->connexions_1h = n_(9);
	al("qc:latency:*", "P0", 300);
	chercher();
	CHECK(S.c.dossiers[0].preuves[0].code == MH_ITN_PR_RELAYEE && inv_a_preuve(&S.c.dossiers[0], MH_ITN_PR_RECONNEXIONS));
	S.n = 0;
	m->solutions = n_(8);
	m->ecart_h_mm = n_(5000);
	m->ecart_v_mm = n_(0);
	m->part_pm = n_(1000);
	al("watch:moved:*", "P0", 300);
	chercher();
	CHECK(dit(&S.c.dossiers[0], MH_ITN_Q_POSITION, MH_ITN_CERT_TRES_PROBABLE));
}

/* ---- une base reçue, mais mal ---- */

static const mh_interne_cause *avec_alerte(const char *cle)
{
	S.n = 0;
	al(cle, "A", 300);
	chercher();
	return &S.c.dossiers[0];
}

static void essai_contradictions(void)
{
	neuve(10);
	mh_interne_mesures *m = saine("A");
	m->crc_pm = n_(40);
	CHECK(dit(avec_alerte("qc:crc:*"), MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_TRES_PROBABLE));
	m->sats = n_(9);
	CHECK(dit(avec_alerte("qc:crc:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	CHECK(inv_a_preuve(&S.c.dossiers[0], MH_ITN_PR_TRAMES) && inv_a_preuve(&S.c.dossiers[0], MH_ITN_PR_SATELLITES));
	m->crc_pm = n_(0);
	CHECK(dit(avec_alerte("watch:equipment:*"), MH_ITN_Q_ANTENNE, MH_ITN_CERT_TRES_PROBABLE));
	/* La Station dit son récepteur muet, le hub reçoit ses corrections. */
	m->sats = n_(30);
	m->octet_s = n_(90);
	CHECK(dit(avec_alerte("watch:equipment:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE) &&
	      inv_a_preuve(&S.c.dossiers[0], MH_ITN_PR_RECEPTEUR_CONTREDIT));
	m->octet_s = n_(1);
	/* Des époques manquantes avec des coupures : la liaison les explique. */
	m->trous_pm = n_(400);
	CHECK(dit(avec_alerte("watch:equipment:*"), MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_POSSIBLE));
	m->trous_pm = n_(0);
	/* L'alerte est encore ouverte, plus aucune mesure ne la soutient. */
	CHECK(dit(avec_alerte("watch:equipment:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	m->crc_pm = (mh_interne_nombre){0};
	CHECK(dit(avec_alerte("qc:crc:*"), MH_ITN_Q_RECEPTEUR, MH_ITN_CERT_POSSIBLE));
	/* Position mesurée bonne : l'alerte et la mesure se contredisent. */
	m->solutions = n_(8);
	m->ecart_h_mm = n_(10);
	m->ecart_v_mm = n_(-10);
	m->part_pm = n_(0);
	CHECK(dit(avec_alerte("ppp:offset:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE) &&
	      inv_a_preuve(&S.c.dossiers[0], MH_ITN_PR_POSITION_BONNE));
	m->solutions = (mh_interne_nombre){0};
	CHECK(dit(avec_alerte("ppp:offset:*"), MH_ITN_Q_POSITION, MH_ITN_CERT_POSSIBLE) && manque(&S.c.dossiers[0], MH_ITN_M_POSITION));
	/* Un saut entre deux bases : le hub dit laquelle, ou non. */
	CHECK(dit(avec_alerte("rtk:motion:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	S.j[0] = json_pack("{s:s}", "culprit", "base");
	S.a[0].donnees = S.j[0];
	chercher();
	CHECK(dit(&S.c.dossiers[0], MH_ITN_Q_POSITION, MH_ITN_CERT_POSSIBLE));
}

static void essai_horloge(void)
{
	neuve(1);
	mh_interne_mesures *m = saine("A");
	m->latence_ms = m->decalage_ms = n_(9000);
	m->reception = MH_ITN_R_RETARD;
	S.mh.decalage_commun = MH_ITN_INCONNU;
	CHECK(dit(avec_alerte("qc:latency:*"), MH_ITN_Q_LIAISON, MH_ITN_CERT_POSSIBLE));
	CHECK(dit(&S.c.seules[0], MH_ITN_Q_LIAISON, MH_ITN_CERT_POSSIBLE)); /* sans son alerte, la même */
	/* Personne ne dit si la machine du hub est à l'heure. */
	S.mh.horloge_ok = MH_ITN_INCONNU;
	CHECK(dit(avec_alerte("qc:latency:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE) && manque(&S.c.dossiers[0], MH_ITN_M_HORLOGE));
	/* Elle se dit non synchronisée, et toutes les bases suivies sont en retard. */
	S.mh.horloge_ok = MH_ITN_NON;
	CHECK(dit(avec_alerte("qc:latency:*"), MH_ITN_Q_HORLOGE, MH_ITN_CERT_POSSIBLE));
	S.h.bases_suivies = 2;
	CHECK(dit(avec_alerte("qc:latency:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	S.mh.decalage_commun = MH_ITN_OUI;
	CHECK(dit(avec_alerte("qc:latency:*"), MH_ITN_Q_HORLOGE, MH_ITN_CERT_TRES_PROBABLE));
	S.mh.horloge_ok = MH_ITN_OUI; /* les deux se contredisent */
	CHECK(dit(avec_alerte("qc:latency:*"), MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	/* Des coupures répétées sont celles de la base, quelle que soit l'horloge du hub. */
	m->connexions_1h = n_(9);
	CHECK(dit(avec_alerte("qc:latency:*"), MH_ITN_Q_LIAISON, MH_ITN_CERT_TRES_PROBABLE));
}

static void essai_revenue(void)
{
	neuve(4);
	mh_interne_mesures *m = saine("A");
	al("base:silent:*", "A", 5000)->fermee_s = 900;
	m->coupure_debut_s = n_(5060);
	m->coupure_fin_s = n_(900);
	m->marche_s = n_(5059);
	chercher();
	CHECK(dit(&S.c.dossiers[0], MH_ITN_Q_STATION, MH_ITN_CERT_TRES_PROBABLE) && S.c.dossiers[0].precision == MH_ITN_PREC_REDEMARREE);
	m->marche_s = n_(5060);
	chercher();
	CHECK(S.c.dossiers[0].precision == MH_ITN_PREC_RESEAU);
	/* Trop courte : sans compte rendu, rien ne prouve que la Station s'était tue. Un redémarrage reste un fait. */
	m->coupure_debut_s = n_(900 + MH_ITN_COUPURE_COURTE_S);
	chercher();
	CHECK(S.c.dossiers[0].precision == MH_ITN_PREC_RESEAU);
	m->coupure_debut_s = n_(900 + MH_ITN_COUPURE_COURTE_S - 1);
	chercher();
	CHECK(dit(&S.c.dossiers[0], MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE) && !S.c.dossiers[0].n_manques);
	m->marche_s = n_(1000);
	chercher();
	CHECK(S.c.dossiers[0].precision == MH_ITN_PREC_REDEMARREE);
	m->coupure_debut_s = (mh_interne_nombre){0};
	chercher();
	CHECK(dit(&S.c.dossiers[0], MH_ITN_Q_INDECIDABLE, MH_ITN_CERT_AUCUNE));
	/* Revenue : plus rien à dire sur sa fiche. */
	mh_interne_entree e = entree();
	const mh_interne_cause *v[MH_ITN_CAUSES_BASE];
	CHECK(mh_interne_causes_de_base(&e, &S.c, 0, v, MH_ITN_CAUSES_BASE) == 0);
}

/* Une base muette dont l'antenne a aussi bougé : le silence d'abord, la position ensuite. */
static void essai_deux_pannes(void)
{
	neuve(10);
	saine("Z");
	mh_interne_mesures *m = muette("A", 200, 210);
	m->solutions = n_(8);
	m->ecart_h_mm = n_(5000);
	m->ecart_v_mm = n_(0);
	m->part_pm = n_(1000);
	al("watch:moved:*", "A", 9000)->niveau = "critical";
	mh_interne_entree e = entree();
	const mh_interne_cause *v[MH_ITN_CAUSES_BASE];
	for (int tour = 0; tour < 2; tour++) { /* avant, puis après l'alerte « muette » */
		chercher();
		CHECK(mh_interne_causes_de_base(&e, &S.c, 1, v, MH_ITN_CAUSES_BASE) == 2);
		CHECK(dit(v[0], MH_ITN_Q_STATION, MH_ITN_CERT_TRES_PROBABLE) && dit(v[1], MH_ITN_Q_POSITION, MH_ITN_CERT_TRES_PROBABLE));
		CHECK(mh_interne_causes_de_base(&e, &S.c, 1, v, 1) == 1 && mh_interne_causes_de_base(&e, &S.c, 0, v, 3) == 0);
		al("base:silent:*", "A", 140)->niveau = "critical";
		e = entree();
	}
}

static void essai_sans_alerte(void)
{
	static const char *const NOMS[] = {"A", "B", "C"};
	neuve(3);
	for (size_t i = 0; i < 3; i++)
		saine(NOMS[i])->telemetrie_s = n_(4000 + 300 * (int64_t)i);
	chercher();
	CHECK(S.c.n_sans_alerte == 1 && dit(&S.c.sans_alerte[0].cause, MH_ITN_Q_SERVICE_HUB, MH_ITN_CERT_POSSIBLE) && S.c.sans_alerte[0].bases == 3);
	S.m[2].telemetrie_s = n_(4601); /* pas ensemble */
	chercher();
	CHECK(S.c.n_sans_alerte == 0);
	S.m[2].telemetrie_s = n_(20); /* une Station joint encore le hub */
	chercher();
	CHECK(S.c.n_sans_alerte == 0);
}

static void essai_memoire(void)
{
	int refus = 0;
	neuve(4);
	muette("A", 400, 420);
	al("base:silent:*", "A", 340);
	chercher();
	for (; refus < 40; refus++) {
		mh_interne_causes c;
		mh_interne_entree e = entree();
		avant_refus = refus;
		int rc = mh_interne_chercher(&e, &c);
		bool sans = avant_refus >= 0;
		avant_refus = -1;
		CHECK(rc == (sans ? 0 : -1) && (sans || (!c.faits && !c.dossiers && !c.seules && !c.deb && !c.v)));
		mh_interne_causes_free(&c);
		if (sans)
			break;
	}
	CHECK(refus > 5 && refus < 40);
}

/* ---- tirages au hasard ---- */

static uint64_t graine = 20261229;

static uint32_t hasard(uint32_t n)
{
	graine += 0x9E3779B97F4A7C15u;
	uint64_t z = graine;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
	return (uint32_t)((z ^ (z >> 31)) >> 32) % n;
}

static mh_interne_nombre peut_etre(int64_t max)
{
	return hasard(5) ? n_(hasard(3) ? (int64_t)hasard((uint32_t)max) : (int64_t)hasard(200)) : (mh_interne_nombre){0};
}

static bool pareilles(const mh_interne_cause *x, const mh_interne_cause *y)
{
	bool ok = x->quoi == y->quoi && x->certitude == y->certitude && x->precision == y->precision &&
		  x->n_preuves == y->n_preuves && x->n_manques == y->n_manques;
	for (size_t i = 0; ok && i < x->n_preuves; i++)
		ok = x->preuves[i].code == y->preuves[i].code && x->preuves[i].n == y->preuves[i].n && x->preuves[i].sur == y->preuves[i].sur;
	for (size_t i = 0; ok && i < x->n_manques; i++)
		ok = x->manques[i] == y->manques[i];
	return ok;
}

static void tirage(size_t vues[MH_ITN_CAUSES])
{
	static const char *const NOMS[] = {"B0", "B1", "B2", "B3", "B4", "B5"};
	size_t nr;
	const mh_interne_regle *r = mh_interne_regles(&nr);
	uint32_t nb = 1 + hasard(6);
	neuve(nb + hasard(4));
	S.h.demarre_s = hasard(4) ? 800000 : hasard(900);
	S.mh = (mh_interne_mesures_hub){.qc_s = peut_etre(60), .agent_s = peut_etre(900), .horloge_ok = (mh_interne_trois)hasard(3),
					.decalage_commun = (mh_interne_trois)hasard(3), .surveillance = hasard(4), .ssr_suivi = hasard(2)};
	for (uint32_t i = 0; i < nb; i++) {
		mh_interne_mesures *m = saine(NOMS[i]);
		S.b[i].vue_s = hasard(8) ? (int64_t)hasard(3000) : MH_ITN_JAMAIS;
		S.b[i].relayee = !hasard(5);
		S.h.relayees += S.b[i].relayee;
		if (!hasard(6))
			S.b[i].etat = (mh_interne_etat)hasard(MH_ITN_E_ARCHIVEE + 1);
		*m = (mh_interne_mesures){.source_ouverte = (mh_interne_trois)hasard(3), .connexions_1h = peut_etre(9),
					  .reception = (mh_interne_reception)hasard(MH_ITN_RECEPTIONS), .reception_s = peut_etre(60),
					  .decalage_ms = peut_etre(9000), .telemetrie_s = peut_etre(4000), .octet_s = peut_etre(90),
					  .marche_s = peut_etre(4000), .sortie = (mh_interne_trois)hasard(3), .latence_ms = peut_etre(5000),
					  .latence_24h_ms = peut_etre(900), .crc_pm = peut_etre(20), .trous_pm = peut_etre(400),
					  .sats = peut_etre(40), .sats_24h = peut_etre(40), .solutions = peut_etre(9),
					  .ecart_h_mm = peut_etre(100), .ecart_v_mm = peut_etre(100), .part_pm = peut_etre(1001),
					  .ecart_1005_mm = peut_etre(1000), .changee_s = peut_etre(100000),
					  .coupure_debut_s = peut_etre(4000), .coupure_fin_s = peut_etre(4000), .contact_s = peut_etre(400), .crc_monte = !hasard(9), .premiere_s = peut_etre(400)};
	}
	size_t n = hasard(12);
	for (size_t i = 0; i < n; i++) {
		const char *f = !hasard(3) ? r[hasard(4)].forme : r[hasard((uint32_t)nr)].forme;
		bool avec = strchr(f, '*') && mh_interne_regle_de(f)->lien != MH_ITN_L_COMMUNE;
		mh_interne_alerte *a = al(f, NOMS[hasard(nb)], hasard(4000));
		if (!avec)
			a->base = nullptr;
		if (!hasard(4))
			a->fermee_s = hasard((uint32_t)a->ouverte_s + 1);
		if (mh_interne_regle_de(f)->lien == MH_ITN_L_COMMUNE)
			a->donnees = S.j[S.n - 1] = json_pack("{s:[s, s], s:[s]}", "mountpoints", "B0", "B1", "sources", hasard(3) ? "hub" : "stations");
	}
	chercher();
	for (size_t i = 0; i < S.d.n; i++)
		vues[S.c.dossiers[i].quoi]++;
	/* Les mêmes, dans l'ordre inverse. */
	static mh_interne_alerte a[MAX];
	static mh_interne_base b[MAX];
	static mh_interne_mesures m[MAX];
	for (size_t i = 0; i < S.n; i++)
		a[i] = S.a[S.n - 1 - i];
	for (size_t i = 0; i < S.nb; i++) {
		b[i] = S.b[S.nb - 1 - i];
		m[i] = S.m[S.nb - 1 - i];
	}
	mh_interne_dossiers d;
	mh_interne_causes c;
	CHECK(mh_interne_ranger(a, S.n, b, S.nb, &S.h, &d) == 0);
	mh_interne_entree e = {.a = a, .n = S.n, .b = b, .m = m, .nb = S.nb, .hub = &S.h, .mh = &S.mh, .d = &d};
	CHECK(mh_interne_chercher(&e, &c) == 0);
	for (size_t i = 0; i < d.n; i++)
		CHECK(pareilles(&c.dossiers[i], &S.c.dossiers[i]));
	for (size_t i = 0; i < S.nb; i++)
		CHECK(pareilles(&c.seules[i], &S.c.seules[S.nb - 1 - i]));
	mh_interne_causes_free(&c);
	mh_interne_dossiers_free(&d);
}

static void essai_groupe_mesures(void)
{
	for (int k = 0; k < 4; k++) {
		neuve(k == 2 ? 3 : 5);
		const char *noms[] = {"A", "B", "C"};
		for (int i = 0; i < 3; i++) {
			muette(noms[i], 900, k == 0 && i < 2 ? 20 : k == 1 ? -1 : 910);
			al("base:silent:*", noms[i], 820);
		}
		chercher();
		mh_interne_certitude niveau = k == 3 ? MH_ITN_CERT_TRES_PROBABLE : MH_ITN_CERT_POSSIBLE;
		CHECK(S.d.n == 1 && dit(&S.c.dossiers[0], MH_ITN_Q_GROUPE, niveau));
		CHECK(dit(&S.c.seules[0], MH_ITN_Q_GROUPE, niveau));
		if (k == 0)
			CHECK(S.c.dossiers[0].n_preuves >= 2 && S.c.dossiers[0].preuves[1].n == 2);
	}
}

static void essai_rebranchement(void)
{
	for (int k = 0; k < 4; k++) {
		neuve(5);
		al("caster:down", nullptr, 1000)->fermee_s = k == 3 ? 151 : 8;
		const char *noms[] = {"A", "B", "C", "D", "E"};
		for (int i = 0; i < 5; i++) {
			muette(noms[i], 990, k % 2 ? -1 : 20);
			if (k)
				al("base:silent:*", noms[i], 800);
		}
		chercher();
		CHECK((S.c.seules[0].quoi == MH_ITN_Q_CASTER) == (k != 3));
		if (k == 1 || k == 2)
			CHECK(S.d.n == 1 && !S.d.v[0].revenu && S.c.dossiers[0].quoi == MH_ITN_Q_CASTER);
	}
}

static void essai_reste_muette(void)
{
	neuve(5);
	muette("A", 72000, 20)->octet_s = n_(800);
	saine("B");
	al("base:silent:*", "A", 71900);
	al("base:silent:*", "B", 71900)->fermee_s = 71580;
	chercher();
	CHECK(S.d.n == 2 && S.c.dossiers[0].quoi == MH_ITN_Q_RECEPTEUR);
	CHECK(S.c.seules[0].quoi == MH_ITN_Q_RECEPTEUR);
}

static void essai_revue(void)
{
	neuve(5);
	S.h.demarre_s = 201;
	muette("A", 50, 20)->octet_s = n_(300);
	CHECK(seule()->quoi == MH_ITN_Q_RECEPTEUR);
	S.m[0].octet_s = n_(1);
	chercher();
	mh_interne_point trajet[4];
	CHECK(mh_interne_constater(S.b, S.m, S.c.faits, &S.h, &S.c.hub, trajet) != MH_ITN_K_DEMARRAGE);
}

int main(int argc, char **argv)
{
	long tirages = argc > 1 ? strtol(argv[1], nullptr, 10) : 100000;
	essai_groupe_mesures();
	essai_rebranchement();
	essai_reste_muette();
	essai_revue();
	essai_bornes();
	essai_muette();
	essai_caster_muet();
	essai_plus_large();
	essai_retiree();
	essai_relayee();
	essai_fiche();
	essai_contradictions();
	essai_horloge();
	essai_revenue();
	essai_deux_pannes();
	essai_sans_alerte();
	essai_memoire();
	size_t vues[MH_ITN_CAUSES] = {0};
	long k = 0;
	for (; k < tirages && failures < 20; k++)
		tirage(vues);
	/* Des tirages qui ne feraient jamais dire une cause ne l'éprouveraient pas. */
	for (int q = MH_ITN_Q_INDECIDABLE; q < MH_ITN_CAUSES; q++)
		if (tirages >= 10000 && failures < 20 && vues[q] < 20) {
			failures++;
			fprintf(stderr, "cause jamais tirée : %s\n", mh_interne_quoi_str((mh_interne_quoi)q));
		}
	neuve(0);
	printf("causes : %d contrôles, %d échec(s), %ld tirages\n", checks, failures, k);
	return failures ? 1 : 0;
}
