/*
 * Alerte « hub:qc_stalled » (mh_check_hub_services). Règle du hub C :
 *   active = (bases surveillées > 0) ET (bases vivantes > 0), comme le hub Rust
 *            (crates/hub/src/poller.rs, check_hub_services) ;
 *   - base surveillée : état ni « archived » ni « quarantine », et (qc_enabled OU origin = 'local') ;
 *   - base vivante : (qc_enabled OU origin = 'local') et vue il y a moins de 2 min, QUEL QUE SOIT
 *     son état (le Rust ne filtre pas l'état ici) : une base en quarantaine ou archivée compte.
 *   alerte = active ET dernier résultat QC plus vieux que 300 s, comme le Rust.
 * ÉCART VOULU avec le Rust (issue #163, décision du propriétaire du 08/12/2026) : quand le QC n'a
 * encore rien écrit (table stream_qc vide), le hub C attend 5 minutes avant d'alerter ; le Rust
 * alerte tout de suite (fausse alerte critique sur un hub neuf).
 *
 * Lancer avec une base PostgreSQL jetable : tools/base_jetable.sh (adresse dans MH_PUB_DB_URL),
 * ou pg_virtualenv (variables PG* de libpq). Les tables sont temporaires (pg_temp).
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "poller.h"

static int echecs;

/* Requêtes toujours littérales (mh_q refuse un texte construit à l'exécution). */
static void commande_r(PGresult *r, const char *sql)
{
	if (!mh_db_ok(r))
		fprintf(stderr, "%s : %s\n", sql, PQresultErrorMessage(r));
	assert(mh_db_ok(r));
	PQclear(r);
}
#define commande(db, SQL) commande_r(mh_q((db), SQL, 0, nullptr, nullptr), SQL)

static int64_t alertes_ouvertes(mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT count(*) FROM alerts WHERE key = 'hub:qc_stalled'"
			    " AND level = 'critical' AND resolved_at IS NULL", 0, nullptr, nullptr);
	assert(mh_db_ok(r));
	int64_t n = mh_db_i64(r, 0, 0);
	PQclear(r);
	return n;
}

/* Un tour de surveillance, puis comparaison du nombre d'alertes ouvertes avec l'attendu. */
static mh_poller P;

static void verifier(mh_db *db, const char *nom, int64_t attendu)
{
	mh_check_hub_services(&P, db);
	int64_t n = alertes_ouvertes(db);
	printf("%-58s attendu %lld, obtenu %lld%s\n", nom, (long long)attendu, (long long)n,
	       n == attendu ? "" : "  <-- ÉCART");
	if (n != attendu)
		echecs++;
}

static void vider(mh_db *db)
{
	commande(db, "DELETE FROM bases");
	commande(db, "DELETE FROM stream_qc");
	commande(db, "DELETE FROM alerts");
}

/* Un cas : lignes de « bases » (liste VALUES, ou "" pour aucune base), lignes de « stream_qc »
 * (liste VALUES, ou "" pour une table vide), alerte attendue (0 ou 1). */
#define cas(db, nom, BASES, QC, attendu)                                                  \
	do {                                                                              \
		vider(db);                                                                \
		P = (mh_poller){0};                                                       \
		if (sizeof(BASES) > 1)                                                    \
			commande(db, "INSERT INTO bases VALUES " BASES);                  \
		if (sizeof(QC) > 1)                                                       \
			commande(db, "INSERT INTO stream_qc VALUES " QC);                 \
		verifier(db, nom, attendu);                                               \
	} while (0)

/* QC vide et hub actif : pas d'alerte au premier tour, mais le délai de 5 minutes est armé ; une
 * fois le délai passé (échéance forcée dans le passé), l'alerte est levée. */
#define cas_grace(db, nom, BASES)                                                         \
	do {                                                                              \
		cas(db, nom " : premier tour, grâce", BASES, "", 0);                      \
		printf("%-58s %s\n", nom " : délai armé", P.qc_deadline_ms ? "oui" : "non  <-- ÉCART"); \
		if (!P.qc_deadline_ms)                                                    \
			echecs++;                                                         \
		P.qc_deadline_ms = 1;                                                     \
		verifier(db, nom " : délai passé", 1);                                    \
	} while (0)

#define VIVANTE "now()"
#define MUETTE "now()-interval '1 hour'"
#define QC_VIEUX "(now()-interval '10 minutes')"
#define QC_FRAIS "(now()-interval '1 minute')"

static void passage_agent(mh_poller *p, mh_db *db, int64_t ouvertes, int64_t total)
{
	mh_check_agent(p, db);
	PGresult *r = mh_q(db, "SELECT count(*) FILTER (WHERE resolved_at IS NULL), count(*)"
			   " FROM alerts WHERE key = 'host:agent'", 0, nullptr, nullptr);
	assert(mh_db_ok(r));
	assert(mh_db_i64(r, 0, 0) == ouvertes && mh_db_i64(r, 0, 1) == total);
	PQclear(r);
}

static void essai_agent(mh_db *db)
{
	mh_config cfg = {0};
	mh_poller p = {.cfg = &cfg, .horloge_hote = true, .debut_hote_ms = -601000};
	commande(db, "CREATE TEMP TABLE host_state (id int, inventory jsonb, updated_at timestamptz)");
	commande(db, "INSERT INTO host_state VALUES (1, '{\"cpus\":4}', now() - interval '601 seconds')");
	passage_agent(&p, db, 0, 0);
	cfg.host_agent_token = "essai";
	/* Agent réglé qui n'a jamais rien envoyé : un avis aussi, avec son propre texte. */
	commande(db, "UPDATE host_state SET inventory = '{}'");
	passage_agent(&p, db, 1, 1);
	commande(db, "DO $$ BEGIN ASSERT (SELECT message LIKE 'l''agent de la machine n''a encore rien envoyé%' FROM alerts"
		     " WHERE key = 'host:agent'); END $$");
	commande(db, "DELETE FROM alerts");
	commande(db, "UPDATE host_state SET inventory = '{\"cpus\":4}'");
	p.horloge_hote = false;
	passage_agent(&p, db, 0, 0);
	p.debut_hote_ms -= 601000;
	for (int i = 0; i < 3; i++)
		passage_agent(&p, db, 1, 1);
	commande(db, "UPDATE host_state SET updated_at = now()");
	passage_agent(&p, db, 0, 1);
	commande(db, "UPDATE host_state SET updated_at = now() - interval '601 seconds'");
	passage_agent(&p, db, 1, 2);
}

static void essai_base(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	mh_db *db = mh_db_connect_single(url ? url : "");
	assert(db);
	commande(db, "SET search_path = pg_temp");
	commande(db, "CREATE TEMP TABLE bases (mountpoint text, state text, origin text, qc_enabled boolean,"
		     " last_seen_at timestamptz)");
	commande(db, "CREATE TEMP TABLE stream_qc (at timestamptz)");
	commande(db, "CREATE TEMP TABLE transform_rules (target_mount text, enabled boolean, status_at timestamptz,"
		     " created_at timestamptz)");
	commande(db, "CREATE TEMP TABLE alerts (key text, level text, source text, mountpoint text, message text,"
		     " data jsonb, resolved_at timestamptz, notified_at timestamptz, resolve_notified_at timestamptz,"
		     " owner_notified_at timestamptz)");
	commande(db, "CREATE UNIQUE INDEX ON alerts (key) WHERE resolved_at IS NULL");

	essai_agent(db);

	/* Hub neuf : une base locale vivante, stream_qc vide : 5 minutes de grâce (écart voulu, #163). */
	cas_grace(db, "hub neuf, base locale vivante, QC vide", "('A','active','local',false," VIVANTE ")");
	/* Base distante surveillée par qc_enabled seulement. */
	cas_grace(db, "base distante qc_enabled vivante, QC vide", "('A','active','remote',true," VIVANTE ")");
	/* Base distante ni locale ni suivie par le QC : rien à surveiller. */
	cas(db, "base distante sans QC vivante, QC vide", "('A','active','remote',false," VIVANTE ")", "", 0);
	/* Aucune base vivante : pas d'alerte, même QC vide ou vieux. */
	cas(db, "base surveillée muette, QC vide", "('A','active','local',true," MUETTE ")", "", 0);
	cas(db, "base surveillée muette, QC vieux", "('A','active','local',true," MUETTE ")", QC_VIEUX, 0);
	cas(db, "base surveillée jamais vue (NULL), QC vide", "('A','active','local',true,NULL)", "", 0);
	cas(db, "aucune base, QC vide", "", "", 0);
	/* Résultat QC récent : pas d'alerte ; vieux de 10 min : alerte. */
	cas(db, "base vivante, QC frais", "('A','active','local',true," VIVANTE ")", QC_FRAIS, 0);
	cas(db, "base vivante, QC vieux", "('A','active','local',true," VIVANTE ")", QC_VIEUX, 1);
	cas(db, "base dégradée vivante, QC vieux", "('A','degraded','local',true," VIVANTE ")", QC_VIEUX, 1);
	/* Aucune base surveillée (quarantaine, archivée) : pas d'alerte, même vivantes. */
	cas(db, "quarantaine + archivée vivantes seules, QC vieux",
	    "('Q','quarantine','local',true," VIVANTE "), ('R','archived','local',true," VIVANTE ")", QC_VIEUX, 0);
	cas(db, "quarantaine vivante seule, QC vide", "('Q','quarantine','local',true," VIVANTE ")", "", 0);
	/* Les deux comptes sont séparés dans le Rust : une base en quarantaine (ou archivée) vivante
	 * suffit pour « vivante », une autre base, muette, suffit pour « surveillée ». */
	cas(db, "quarantaine vivante + base surveillée muette, QC vieux",
	    "('Q','quarantine','local',true," VIVANTE "), ('A','active','local',true," MUETTE ")", QC_VIEUX, 1);
	cas_grace(db, "quarantaine vivante + base surveillée muette, QC vide",
		  "('Q','quarantine','local',true," VIVANTE "), ('A','active','local',true," MUETTE ")");
	cas_grace(db, "archivée vivante + base surveillée muette, QC vide",
		  "('R','archived','local',true," VIVANTE "), ('A','active','local',true," MUETTE ")");
	cas(db, "archivée vivante + base surveillée muette, QC vieux",
	    "('R','archived','local',true," VIVANTE "), ('A','active','local',true," MUETTE ")", QC_VIEUX, 1);
	cas(db, "quarantaine vivante + base surveillée muette, QC frais",
	    "('Q','quarantine','local',true," VIVANTE "), ('A','active','local',true," MUETTE ")", QC_FRAIS, 0);
	/* Une base vivante hors surveillance (distante sans QC) ne compte pas comme vivante. */
	cas(db, "distante sans QC vivante + base surveillée muette, QC vieux",
	    "('X','active','remote',false," VIVANTE "), ('A','active','local',true," MUETTE ")", QC_VIEUX, 0);

	/* Suite sur la même table d'alertes : grâce, délai passé, premier résultat, arrêt, quarantaine. */
	vider(db);
	P = (mh_poller){0};
	commande(db, "INSERT INTO bases VALUES ('A','active','local',true,now())");
	verifier(db, "suite : hub neuf, premier tour, grâce", 0);
	verifier(db, "suite : deuxième tour, toujours la grâce", 0);
	P.qc_deadline_ms = 1;
	verifier(db, "suite : délai de 5 minutes passé, alerte levée", 1);
	commande(db, "INSERT INTO stream_qc VALUES (now())");
	verifier(db, "suite : premier résultat QC, alerte résolue", 0);
	assert(P.qc_deadline_ms == 0);
	commande(db, "UPDATE stream_qc SET at = now() - interval '10 minutes'");
	verifier(db, "suite : QC arrêté depuis 10 min, alerte levée", 1);
	commande(db, "UPDATE bases SET state = 'quarantine'");
	verifier(db, "suite : seule base mise en quarantaine, alerte résolue", 0);
	/* Base inactive pendant la grâce : le délai est remis à zéro. */
	vider(db);
	P = (mh_poller){0};
	commande(db, "INSERT INTO bases VALUES ('A','active','local',true,now())");
	verifier(db, "suite : grâce armée", 0);
	commande(db, "UPDATE bases SET last_seen_at = now() - interval '1 hour'");
	verifier(db, "suite : base devenue muette pendant la grâce", 0);
	assert(P.qc_deadline_ms == 0);

	mh_db_close_single(db);
}

/* La règle seule (mh_qc_stalled), horloge simulée. Avec un résultat QC : exactement 300 s ne suffit
 * pas (« > 300.0 » du Rust), 300,001 s suffit. Table vide : 5 minutes de grâce à partir du premier
 * tour actif. « surveillée » et « vivante » sont deux comptes séparés. */
static void essai_regle(void)
{
	mh_poller p = {0};
	assert(!mh_qc_stalled(&p, 0, 0, false, 0, 0));
	assert(!mh_qc_stalled(&p, 1, 1, false, 0, 600000));
	assert(!mh_qc_stalled(&p, 1, 1, false, 0, 899999));
	assert(mh_qc_stalled(&p, 1, 1, false, 0, 900000));
	assert(!mh_qc_stalled(&p, 1, 1, true, 0, 901000));
	assert(!mh_qc_stalled(&p, 1, 1, true, 300.0, 1201000));
	assert(mh_qc_stalled(&p, 1, 1, true, 300.001, 1202000));
	assert(mh_qc_stalled(&p, 3, 1, true, 600, 1202000));
	assert(!mh_qc_stalled(&p, 0, 0, false, 0, 1203000));
	assert(!mh_qc_stalled(&p, 1, 1, false, 0, 1800000));
	/* Une seule des deux conditions : jamais d'alerte, et la grâce n'est pas armée. */
	p = (mh_poller){0};
	assert(!mh_qc_stalled(&p, 0, 1, true, 600, 0) && !mh_qc_stalled(&p, 1, 0, true, 600, 0));
	assert(!mh_qc_stalled(&p, 0, 1, false, 0, 0) && !mh_qc_stalled(&p, 1, 0, false, 0, 0));
	assert(p.qc_deadline_ms == 0);
}

/* Essai de la règle de grâce, indépendant de l’effectif. Une base est déjà visible,
 * mais le superviseur ne la découvre qu'au tour suivant. Le témoin sans grâce
 * alerte avant même la clôture de la première fenêtre. Aucune hypothèse sur
 * l'heure de l'incident historique, qui n'a pas été enregistrée. */
static void essai_premiere_fenetre(void)
{
	const int64_t n = 1;
	mh_poller p = {0};
	const int64_t debut = 1000, flux = debut + 30000;
	const int64_t fin = flux + 10000, validation = fin + 2000;
	const int64_t tours[] = {debut, flux, fin, validation - 1, validation, validation + 300000,
				 validation + 300001};
	for (size_t i = 0; i < sizeof tours / sizeof tours[0]; i++) {
		int64_t tour = tours[i];
		bool ecrit = tour >= validation;
		double age = ecrit ? (double)(tour - validation) / 1000.0 : 0;
		bool sans_grace = !ecrit || age > 300.0;
		bool alerte = mh_qc_stalled(&p, n, n, ecrit, age, tour);
		printf("QC %lld base, ms : début %lld, flux %lld, fin %lld, validation %lld, "
		       "tour %lld, sans grâce %d, alerte %d\n",
		       (long long)n, (long long)debut, (long long)flux, (long long)fin,
		       (long long)validation, (long long)tour, sans_grace, alerte);
		if (!ecrit)
			assert(sans_grace && !alerte && p.qc_deadline_ms == debut + 300000);
		else
			assert(alerte == (tour > validation + 300000) && !p.qc_deadline_ms);
	}
	/* Une table toujours vide après le délai reste un vrai défaut. */
	p = (mh_poller){0};
	assert(!mh_qc_stalled(&p, n, n, false, 0, debut));
	assert(mh_qc_stalled(&p, n, n, false, 0, debut + 300000));
}

int main(void)
{
	essai_regle();
	essai_premiere_fenetre();
	essai_base();
	fflush(stdout);
	if (echecs) {
		fprintf(stderr, "test_qc_demarrage : %d cas en écart avec la règle attendue\n", echecs);
		return 1;
	}
	puts("test_qc_demarrage : tous les cas suivent la règle attendue (Rust, plus la grâce voulue)");
	return 0;
}
