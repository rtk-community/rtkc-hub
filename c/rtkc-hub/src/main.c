/*
 * mh-backoffice : programme principal du hub C (équivalent de crates/hub/src/bin/backoffice.rs).
 *
 * Configuration, journal, base (groupe de connexions, migrations sqlx), serveur HTTP et HTTPS,
 * premier démarrage (bootstrap.c), tâches de fond (programme mh-poller ; surveillance du frontal
 * public dans un fil, frontal.c), arrêt propre. Voir docs/hub-c/suivi.md.
 */
#include <inttypes.h>
#include <locale.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "conservation.h"
#include "app.h"
#include "arret.h"
#include "bootstrap.h"
#include "castercfg.h"
#include "comptes.h"
#include "csp.h"
#include "securite_demarrage.h"
#include "statics.h"
#include "db.h"
#include "fond.h"
#include "frontal.h"
#include "log.h"
#include "alertes_directes.h"
#include "mail.h"
#include "notify.h"
#include "mapi.h"
#include "journal.h"
#include "migrate.h"
#include "poller_relance.h"
#include "repere_reference.h"
#include "rinex_job.h"
#include "server.h"

#include "rover_gw.h"
#include "routes_dns_repartition.h"
#include "routes_vbs_journal.h"
#include "routes_vbs_zones.h"

#include "mh_common.h"

/* Une alerte du démarrage : journal (tracing::warn!) puis securite::alerte au niveau critique. */
struct demarrage_ctx {
	const mh_config *cfg;
	mh_db *db;
};

/* SMTP_URL sans chiffrement demandé, vers un serveur non local (mail.c) : une alerte dans Vigie, refermée
 * au démarrage qui suit la correction. Pas de courriel ici : il retarderait le démarrage si le serveur de
 * courriel ne répond pas. */
static void controle_courriel(const mh_config *cfg, mh_db *db)
{
#define COURRIEL_QUE_FAIRE                                                                                              \
	" Que faire : dans .env, ajouter ?tls=required à la fin de SMTP_URL (à la place du tls= déjà écrit). Si les "      \
	"courriels ne partent plus, la raison est dans docker compose logs backoffice : sans STARTTLS, employer "          \
	"smtps://…:465 ; certificat refusé, en mettre un valable sur le serveur. Un serveur de votre réseau qui ne sait "  \
	"pas chiffrer : ?tls=none, tout part alors en clair. Puis docker compose up -d backoffice "                        \
	"(docs/exploitation/securite-par-defaut.md, § 5)."
	static const struct {
		int cas;
		const char *cle, *message;
	} A[] = {
		{MH_SMTP_CLAIR_OUI, "securite:demarrage:courriel-clair",
		 "Les courriels du hub partent en clair, ou le peuvent si le serveur ne propose pas le chiffrement : les "
		 "liens « mot de passe oublié », et le mot de passe SMTP s'il y en a un, peuvent être lus en chemin. Cause "
		 "probable : SMTP_URL sans chiffrement exigé, ou avec ?tls=none." COURRIEL_QUE_FAIRE},
		{MH_SMTP_CLAIR_REFUSE, "securite:demarrage:courriel-starttls",
		 "SMTP_URL porte un mot de passe sans exiger le chiffrement : le hub exige maintenant STARTTLS, et n'envoie "
		 "plus aucun courriel si le serveur ne le propose pas ou si son certificat n'est pas reconnu. Cause "
		 "probable : SMTP_URL sans ?tls=required." COURRIEL_QUE_FAIRE},
	};
	int cas = cfg->smtp_url && cfg->smtp_from ? mh_smtp_clair(cfg->smtp_url) : MH_SMTP_CLAIR_NON;
	for (size_t i = 0; i < sizeof A / sizeof A[0]; i++) {
		if (A[i].cas != cas) {
			(void)mh_alert_resolve(db, A[i].cle);
			continue;
		}
		mh_warn("%s", A[i].message);
		(void)mh_alert_raise(db, A[i].cle, "warning", "securite", A[i].message);
	}
#undef COURRIEL_QUE_FAIRE
}

static void alerte_demarrage(void *ctx, const char *cle, const char *message)
{
	struct demarrage_ctx *dc = ctx;
	mh_warn("%s", message);
	mh_securite_alerte_cfg(dc->cfg, dc->db, cle, "critical", message);
}

/* Appelé par le serveur au premier SIGTERM ou SIGINT, avant tout le reste de l'arrêt ; et par main quand
 * le serveur s'arrête de lui-même (port déjà pris). */
static void arret_demande(void)
{
	static bool fait;
	if (fait)
		return;
	fait = true;
	if (mh_arret_borner(MH_ARRET_HUB_S, "mh-backoffice", &mh_poller_vif) != 0)
		mh_warn("durée de l'arrêt non bornée");
}

/* Mode démonstration (src/routes_demo.c) : taille du jeu fictif, lue au démarrage. */
void mh_demo_demarrer(void) __attribute__((weak));

int main(int argc, char **argv)
{
	bool check_only = argc > 1 && !strcmp(argv[1], "--verifier-config");
	/* Classes de caractères UTF-8 (towlower : to_lowercase des identifiants). */
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	mh_log_init();
#ifdef __GLIBC__
	/* Un tampon de plus de 1 Mio (RINEX, fichier envoyé) est rendu au système dès qu'il est libéré. Sans
	 * ces réglages, glibc relève ses seuils et chaque fil garde jusqu'à 64 Mio. */
	(void)mallopt(M_MMAP_THRESHOLD, 1024 * 1024);
	(void)mallopt(M_TRIM_THRESHOLD, 1024 * 1024);
#endif
	static mh_app app;
	struct timespec lancement;
	if (clock_gettime(CLOCK_MONOTONIC, &lancement) == 0)
		app.lancement_s = lancement.tv_sec;
	char err[512] = "";
	if (mh_config_from_env(&app.cfg, err, sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	app.version = MH_VERSION;
	if (check_only) {
		mh_info("configuration lue");
		mh_config_free(&app.cfg);
		return 0;
	}
	/* Fichiers que le Rust embarque (include_str!) : lus une fois, avant tout service. */
	if (mh_statics_load(&app.cfg, err, sizeof err) != 0) {
		fprintf(stderr, "Error: fichiers statiques : %s\n", err);
		mh_config_free(&app.cfg);
		return 1;
	}
	if (atexit(mh_statics_free) != 0)
		mh_warn("atexit refusé : fichiers statiques non libérés à la sortie");
	/* Manuel (help.rs : include_str! puis OnceLock) : lu et rendu une fois, avant tout service. */
	if (mh_help_load(&app.cfg, err, sizeof err) != 0) {
		fprintf(stderr, "Error: manuel (pages d'aide) : %s\n", err);
		mh_config_free(&app.cfg);
		return 1;
	}
	if (atexit(mh_help_free) != 0)
		mh_warn("atexit refusé : pages d'aide non libérées à la sortie");
	mh_fiches_charger(&app.cfg); /* fiches d'incident : le hub démarre sans */
	app.db = mh_db_pool_open(app.cfg.database_url, app.cfg.db_pool);
	if (!app.db) {
		mh_config_free(&app.cfg);
		return 1;
	}
	/* reports::spawn_writer : erreurs et avertissements du hub en base (origine « hub »). */
	mh_alertes_directes_regler(&app.cfg);
	if (mh_journal_start(app.cfg.database_url) != 0)
		mh_warn("journal des avertissements en base non lancé");
	/* Migrations : appliquées comme sqlx (MH_MIGRATIONS=verifier pour seulement vérifier). */
	const char *mm = getenv("MH_MIGRATIONS");
	bool apply = !(mm && !strcmp(mm, "verifier"));
	if (mh_migrate(app.cfg.database_url, app.cfg.migrations_dir, apply, err, sizeof err) != 0) {
		mh_error("%s", err);
		mh_journal_stop();
		mh_db_pool_close(app.db);
		mh_config_free(&app.cfg);
		return 1;
	}
	/* Premier démarrage (db::bootstrap) : le hub C démarre sur une base vide sans le Rust. */
	mh_db *db0 = mh_db_acquire(app.db, 10000);
	int brc = db0 ? mh_bootstrap(db0, &app.cfg, err, sizeof err) : -1;
	/* Repère des positions enregistrées (propre au hub C), avant toute tâche de fond. */
	if (brc == 0)
		mh_repere_demarrage(db0);
	if (db0)
		mh_db_release(app.db, db0);
	if (brc != 0) {
		mh_error("%s", db0 ? err : "premier démarrage : base injoignable");
		mh_journal_stop();
		mh_db_pool_close(app.db);
		mh_config_free(&app.cfg);
		return 1;
	}
	/* Politique de sécurité de contenu : réglage du back-office s'il existe (propre au hub C). */
	mh_csp_mode_charger(&app);
	/* Plafond de conservation (audit de conservation, D1 ; propre au hub C) : la purge s'y tient. */
	if (app.cfg.retention_days > MH_CONSERVATION_MAX_JOURS)
		mh_warn("RETENTION_DAYS=%" PRId64 " au-delà du plafond de %d jours : la purge s'en tient à %d jours",
			app.cfg.retention_days, MH_CONSERVATION_MAX_JOURS, MH_CONSERVATION_MAX_JOURS);
	/* Passerelle WebSocket des rovers : table des noms pour mh-poller (vide au démarrage). */
	mh_gw_init(&app.cfg);
	/* Mode démonstration : taille du jeu fictif (banc de charge, MH_MODE_DEMO_TAILLE). */
	if (mh_demo_demarrer)
		mh_demo_demarrer();
	/* Première génération des fichiers du caster (castercfg::sync) ; le caster peut démarrer
	 * après nous. Rechargement en attente au démarrage (RELOAD_PENDING = true du Rust). */
	if (mh_caster_mark_pending(&app.cfg) != 0)
		mh_warn("rechargement en attente non posé (%s)", app.cfg.caster_config_dir);
	db0 = mh_db_acquire(app.db, 10000);
	if (!db0 || mh_caster_sync(db0, &app.cfg, err, sizeof err) < 0)
		mh_warn("configuration initiale du caster différée : %s", db0 ? err : "base injoignable");
	/* Durée du journal de vbsd (propre au hub C) : journal.conf remis d'accord avec le réglage. */
	if (db0)
		mh_vbsj_sync_demarrage(db0, &app.cfg);
	/* Zones de vbsd (propre au hub C) : zones.txt remis d'accord avec le réglage. */
	if (db0)
		mh_vbsz_sync_demarrage(db0, &app.cfg);
	/* Calculs PPK interrompus par l'arrêt précédent (propre au hub C). */
	if (db0)
		mh_ppk_demarrage(db0);
	if (db0)
		mh_db_release(app.db, db0);
	if (app.cfg.auth_off)
		mh_warn("HUB_AUTH=off : MODE SANS CONNEXION (choix explicite) ; réservé à un réseau "
			"de test isolé");
	/* Contrôles du démarrage (securite::verifier_demarrage, backoffice.rs) : HUB_AUTH=off et
	 * administration publiée hors du réseau local (HUB_PUBLISHED_ADMIN) lèvent chacun une alerte
	 * critique, avec courriel aux administrateurs. */
	db0 = mh_db_acquire(app.db, 10000);
	if (db0) {
		const char *pub = getenv("HUB_PUBLISHED_ADMIN");
		struct demarrage_ctx dc = {&app.cfg, db0};
		if (mh_securite_verifier_demarrage(app.cfg.auth_off, pub, pub ? strlen(pub) : 0,
						   alerte_demarrage, &dc) < 0)
			mh_error("contrôles de sécurité du démarrage interrompus : mémoire insuffisante");
		controle_courriel(&app.cfg, db0);
		mh_db_release(app.db, db0);
	} else {
		mh_error("contrôles de sécurité du démarrage impossibles : base injoignable");
	}
	/* Tâches de fond (poller.rs) : programme mh-poller, lancé après la première génération des
	 * fichiers du caster comme spawn_all du Rust, et gardé en marche (poller_relance.h). */
	mh_poller_garder(&app.cfg);
	/* Frontal public (frontal::spawn, R12) : certificat servi sur 443 surveillé. */
	if (mh_frontal_start(app.db) != 0)
		mh_warn("surveillance du frontal public non lancée");
	/* DNS dynamique : alertes seulement (serveur en panne encore dans le DNS), jamais d'écriture. */
	if (mh_dnsr_veille_demarrer(app.cfg.database_url) != 0)
		mh_warn("veille des alertes du DNS dynamique non lancée");
	int rc = mh_server_run(&app, arret_demande);
	arret_demande();
	mh_dnsr_veille_arreter();
	mh_frontal_stop();
	/* Travaux détachés (suites vers le caster) : finis avant de fermer le groupe. */
	mh_fond_attendre();
	if (mh_poller_arreter() != 0)
		rc = rc ? rc : 1;
	mh_journal_stop();
	mh_db_pool_close(app.db);
	mh_config_free(&app.cfg);
	mh_statics_free();
	mh_help_free();
	mh_gw_free_all();
	mh_info("arrêt terminé");
	return rc == 0 ? 0 : 1;
}
