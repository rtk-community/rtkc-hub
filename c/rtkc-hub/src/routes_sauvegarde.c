/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Une demande à la fois, dans un sous-dossier privé du volume de dépôt existant.
 * data/host reste en lecture seule. Pas de chemin fourni par le navigateur. */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "comptes.h"
#include "disque_reserve.h"
#include "host.h"
#include "log.h"
#include "nom_hub.h"
#include "routes_nom_hub.h"
#include "maj_suivi.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "sauvegarde.h"

#include "mh_common.h"

/* Chaque identifiant appartient au compte demandeur. Aucun droit conféré par l'URL. */
#define MAX_OCTETS INT64_C(9663676416)
#define DEMANDE "request.json"
#define DEPOT "upload.json"
#define PART "upload.part"
#define LECTURE (O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)

static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;

bool mh_sauvegarde_admin(mh_ctx *c, int64_t *acteur)
{
	/* Aucune authentification par une URL, même pour un lien temporaire. */
	char jeton[129];
	const mh_slice *autorisation = mh_header_str(c, "authorization");
	bool valide = autorisation ? autorisation->n > 7 && !memcmp(autorisation->p, "Bearer ", 7)
				    : mh_cookie_token(c, jeton);
	mh_wipe(jeton, sizeof jeton);
	if (!valide) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		return false;
	}
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return false;
	mh_user u;
	bool ok = false;
	if (mh_auth_user(c, db, &u) == 0) {
		ok = mh_require(c, &u, MH_ROLE_ADMIN) && mh_require_human(c, &u) == 0 &&
		     mh_step_up(c, db, &u) == 0;
		if (ok && acteur)
			*acteur = u.id;
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
	return ok;
}

static const char *texte(const json_t *o, const char *k)
{
	const json_t *v = json_object_get(o, k);
	const char *s = json_string_value(v);
	return s && strlen(s) == json_string_length(v) ? s : "";
}

static json_int_t nombre(const json_t *o, const char *k)
{
	return json_integer_value(json_object_get(o, k));
}

static bool identifiant(const char *s)
{
	return strlen(s) == 32 && strspn(s, "abcdef0123456789") == 32;
}

static bool nuit(const char *s)
{
	size_t fin = 4;
	if (!strncmp(s, "avant-maj-", 10)) {
		s += 10;
		fin = 6;
	} else if (!strncmp(s, "avant-restauration-", sizeof "avant-restauration-" - 1)) {
		s += sizeof "avant-restauration-" - 1;
		fin = 6;
	}
	return strlen(s) == 9 + fin && strspn(s, "0123456789") == 8 && s[8] == '-' &&
	       strspn(s + 9, "0123456789") == fin;
}

static int hote(void)
{
	const char *p = getenv("HUB_HOST_DIR");
	return open(p && *p ? p : "/var/lib/hub/host", LECTURE | O_DIRECTORY);
}

static int depot(const mh_app *app)
{
	int fd = open(app->cfg.updates_dir, LECTURE | O_DIRECTORY);
	if (fd < 0)
		return -1;
	int d = openat(fd, ".sauvegarde", LECTURE | O_DIRECTORY);
	close(fd);
	return d;
}

static json_t *lire(int d, const char *nom)
{
	int fd = openat(d, nom, LECTURE);
	if (fd < 0)
		return nullptr;
	struct stat st;
	json_t *v = nullptr;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= 1024 * 1024)
		v = json_loadfd(fd, JSON_REJECT_DUPLICATES, nullptr);
	close(fd);
	if (json_is_object(v))
		return v;
	json_decref(v);
	return nullptr;
}

static bool publier(int d, const char *nom, const json_t *objet)
{
	const char *tmp = ".demande.tmp";
	unlinkat(d, tmp, 0);
	int fd = openat(d, tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return false;
	bool ok = objet && !json_dumpfd(objet, fd, JSON_COMPACT) && !fsync(fd);
	ok = !close(fd) && ok && !renameat(d, tmp, d, nom);
	if (!ok)
		unlinkat(d, tmp, 0);
	return ok;
}

#define ENVOI "dernier-envoi.json"

static time_t dernier_envoi(int d)
{
	json_t *v = lire(d, ENVOI);
	time_t date = (time_t)nombre(v, "at");
	json_decref(v);
	return date;
}

static bool recente(time_t date)
{
	time_t maintenant = time(nullptr);
	return date > maintenant - 30 * 86400 && date <= maintenant;
}

bool mh_sauvegarde_recente(const mh_app *app)
{
	int d = depot(app);
	if (d < 0)
		return false;
	time_t date = dernier_envoi(d);
	close(d);
	return recente(date);
}

/* `date` : celle des données téléchargées. L'envoi d'une ancienne copie n'assure pas trente jours
 * de plus, et ne fait pas oublier une copie plus récente déjà téléchargée. */
static void envoyee(mh_app *app, int64_t date)
{
	time_t maintenant = time(nullptr);
	if (date > maintenant)
		date = maintenant;
	pthread_mutex_lock(&verrou);
	int d = depot(app);
	time_t avant = d >= 0 ? dernier_envoi(d) : 0;
	if (avant > date && avant <= maintenant)
		date = avant;
	json_t *v = json_pack("{s:I}", "at", (json_int_t)date);
	bool ok = d >= 0 && publier(d, ENVOI, v) && fsync(d) == 0;
	json_decref(v);
	if (d >= 0)
		close(d);
	pthread_mutex_unlock(&verrou);
	if (!ok) {
		mh_warn("sauvegarde : date du téléchargement non enregistrée");
		return;
	}
	if (!recente(date))
		return;
	mh_db *db = mh_db_acquire(app->db, 10000);
	if (db) {
		mh_alert_resolve(db, MH_HORS_MACHINE_CLE);
		mh_db_release(app->db, db);
	}
}

static json_t *etat(int d)
{
	int h = hote();
	json_t *v = lire(h, "sauvegarde.json");
	if (h >= 0)
		close(h);
	if (!v)
		v = json_pack("{s:[], s:n}", "nightly", "task");
	time_t date = dernier_envoi(d);
	struct tm tm;
	char iso[32];
	if (date > 0 && gmtime_r(&date, &tm) && strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%SZ", &tm))
		json_object_set_new(v, "last_download_utc", json_string(iso));
	json_int_t now = (json_int_t)time(nullptr);
	json_t *t = json_object_get(v, "task");
	bool actif = !strcmp(texte(t, "state"), "running");
	bool disponible = d >= 0 && nombre(v, "at") <= now + 30 && nombre(v, "at") > now - (actif ? 7200 : 900);
	json_object_set_new(v, "available", json_boolean(disponible));
	json_object_set_new(v, "max", json_integer(MAX_OCTETS));
	json_t *q = lire(d, DEMANDE);
	if (q && nombre(q, "at") > now - 900 && strcmp(texte(q, "id"), texte(t, "id"))) {
		json_object_set_new(v, "task", json_pack("{s:s,s:s,s:s,s:s,s:i}", "id", texte(q, "id"),
				    "action", texte(q, "action"), "state", "pending", "step", "wait", "percent", 0));
	} else if (t && ((!disponible && actif) || (!strcmp(texte(t, "state"), "done") &&
		   nombre(t, "expires") && nombre(t, "expires") <= now))) {
		json_object_set_new(t, "state", json_string("failed"));
		json_object_set_new(t, "error", json_string(actif ? "interrupted" : "expired"));
	}
	json_decref(q);
	return v;
}

static void erreur(mh_ctx *c, int code, const char *raison)
{
	mh_resp_json(c, code, json_pack("{s:s}", "error", raison));
}

static void reponse(mh_ctx *c, const char *id)
{
	mh_resp_json(c, 202, json_pack("{s:s}", "id", id));
}

static void demander(mh_ctx *c, int d, int64_t acteur, json_t *v)
{
	json_t *corps = nullptr;
	if (mh_body_value(c, &corps))
		return;
	const char *a = texte(corps, "action"), *src = texte(corps, "source");
	bool charge = !strcmp(a, "upload"), restaure = !strcmp(a, "restore");
	json_int_t taille = nombre(corps, "size"), now = (json_int_t)time(nullptr);
	const json_t *t = json_object_get(v, "task");
	size_t n = json_object_size(corps);
	json_t *detail = json_object_get(corps, "measurements");
	bool copie = !strcmp(a, "backup") && (n == 1 || (n == 2 && json_is_boolean(detail)));
	bool bon = copie || (charge && n == 2 && taille > 0) ||
		   ((!strcmp(a, "download") || !strcmp(a, "preview")) && n == 2 && nuit(src)) ||
		   (restaure && n == 3 && identifiant(src) && json_is_true(json_object_get(corps, "confirm")));
	if (!bon)
		erreur(c, 400, "invalid");
	else if (!json_is_true(json_object_get(v, "available")))
		erreur(c, 503, "unavailable");
	else if (!strcmp(texte(t, "state"), "pending") || !strcmp(texte(t, "state"), "running") || mh_maj_en_cours())
		erreur(c, 409, "busy");
	else if (restaure && (strcmp(texte(t, "id"), src) || strcmp(texte(t, "action"), "preview") ||
		 strcmp(texte(t, "state"), "done") || nombre(t, "expires") <= now || nombre(t, "actor") != acteur))
		erreur(c, 409, "expired");
	else if (restaure && nombre(t, "free") < nombre(t, "needed"))
		mh_resp_json(c, 507, json_pack("{s:s,s:I,s:I}", "error", "space", "free", nombre(t, "free"),
			     "needed", nombre(t, "needed")));
	else if (charge && taille > MAX_OCTETS)
		erreur(c, 413, "large");
	else if (nombre(v, "free") < nombre(v, "needed") + (charge ? 2 * taille : 0))
		mh_resp_json(c, 507, json_pack("{s:s,s:I,s:I}", "error", "space", "free", nombre(v, "free"),
			     "needed", nombre(v, "needed") + (charge ? 2 * taille : 0)));
	else {
		unsigned char alea[16];
		char id[33];
		if (RAND_bytes(alea, 16) != 1) {
			erreur(c, 500, "failed");
			goto fin;
		}
		for (size_t i = 0; i < 16; ++i)
			snprintf(id + 2 * i, 3, "%02x", (unsigned)alea[i]);
		json_t *req = json_pack("{s:s,s:s,s:s,s:I,s:I,s:I}", "id", id, "action", charge ? "preview" : a,
					"source", charge ? "upload" : src, "size", taille, "at", now,
					"actor", (json_int_t)acteur);
		if (!req || (copie && detail && json_object_set(req, "measurements", detail))) {
			json_decref(req);
			erreur(c, 500, "failed");
			goto fin;
		}
		unlinkat(d, DEPOT, 0);
		unlinkat(d, PART, 0);
		if (!publier(d, charge ? DEPOT : DEMANDE, req))
			erreur(c, 500, "failed");
		else {
			mh_warn("sauvegarde : demande %s du compte %" PRId64, a, acteur);
			reponse(c, id);
		}
		json_decref(req);
	}
fin:
	json_decref(corps);
}

static void ajouter(mh_ctx *c, int d, int64_t acteur, const char *id)
{
	mh_qfield offset = {.name = "offset", .type = MH_Q_U64};
	if (mh_query_deny(c, &offset, 1))
		return;
	json_t *r = lire(d, DEPOT);
	json_int_t now = (json_int_t)time(nullptr), fin = nombre(r, "size");
	if (!offset.present || !c->body_len || offset.u > MAX_OCTETS || fin > MAX_OCTETS ||
	    (json_int_t)(offset.u + c->body_len) > fin || strcmp(texte(r, "id"), id) ||
	    nombre(r, "actor") != acteur || (!offset.u && nombre(r, "at") < now - 3600)) {
		erreur(c, 409, "expired");
		goto fini;
	}
	int fd = openat(d, PART, O_WRONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC |
			    (offset.u ? O_APPEND : O_CREAT | O_EXCL), 0600);
	struct stat st;
	bool ok = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
		  st.st_size == (off_t)offset.u;
	/* L'envoi expire après une heure sans données, pas après une heure en tout. */
	if (ok && offset.u && st.st_mtime < now - 3600) {
		close(fd);
		erreur(c, 409, "expired");
		goto fini;
	}
	mh_place p;
	if (ok && mh_place_fichier(fd, &p) == 0 && !mh_reserve_tient(p.total, p.libre, c->body_len)) {
		close(fd);
		mh_api_error(c, MH_E_DISQUE, nullptr, nullptr, 0);
		goto fini;
	}
	size_t pos = 0;
	while (ok && pos < c->body_len) {
		ssize_t n = write(fd, c->body + pos, c->body_len - pos);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			ok = false;
		else
			pos += (size_t)n;
	}
	bool dernier = (json_int_t)(offset.u + pos) == fin;
	if (fd >= 0) {
		if (ok && dernier)
			ok = !fsync(fd);
		ok = !close(fd) && ok;
	}
	if (ok && dernier) {
		ok = !json_object_set_new(r, "at", json_integer(now)) && publier(d, DEMANDE, r);
		unlinkat(d, DEPOT, 0);
	}
	if (ok)
		reponse(c, id);
	else
		erreur(c, 409, "failed");
fini:
	json_decref(r);
}

static void nom_archive(mh_ctx *c, const json_t *meta)
{
	char *garde = mh_nom_hub_garde(c->app);
	const char *nom = garde ? garde : MH_NOM_HUB_DEFAUT;
	/* ASCII pour les anciens navigateurs et nom UTF-8 encodé pour les autres.
	 * Le séparateur de chemin n'est permis dans aucun des deux. */
	char ascii[4 * MH_NOM_HUB_MAX + 1], utf8[12 * MH_NOM_HUB_MAX + 1];
	size_t a = 0, u = 0;
	const char *hex = "0123456789ABCDEF";
	for (size_t i = 0; nom[i] && a + 1 < sizeof ascii && u + 3 < sizeof utf8; i++) {
		unsigned char b = (unsigned char)nom[i];
		bool simple = (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') ||
			      (b >= '0' && b <= '9') || b == '-' || b == '_';
		ascii[a++] = simple ? (char)b : '-';
		if (b < 128) {
			utf8[u++] = simple ? (char)b : '-';
		} else {
			utf8[u++] = '%';
			utf8[u++] = hex[b >> 4];
			utf8[u++] = hex[b & 15];
		}
	}
	free(garde);
	ascii[a] = utf8[u] = 0;
	const char *date = texte(meta, "date"), *version = texte(meta, "version");
	if (strspn(date, "0123456789-") < 10 || !*version ||
	    strspn(version, "0123456789.rc-") != strlen(version))
		return;
	char suffixe[96], valeur[1280];
	snprintf(suffixe, sizeof suffixe, "-%.10s-v%.60s.tar.gz", date, version);
	snprintf(valeur, sizeof valeur, "attachment; filename=\"%s%s\"; filename*=UTF-8''%s%s",
		 ascii, suffixe, utf8, suffixe);
	mh_resp_header(&c->resp, "content-disposition", valeur);
}

static void telecharger(mh_ctx *c, int64_t acteur, const char *id, const json_t *v)
{
	const json_t *t = json_object_get(v, "task");
	if (strcmp(texte(t, "id"), id) || nombre(t, "actor") != acteur ||
	    strcmp(texte(t, "state"), "done") || nombre(t, "expires") <= (json_int_t)time(nullptr) ||
	    (strcmp(texte(t, "action"), "backup") && strcmp(texte(t, "action"), "download"))) {
		erreur(c, 404, "expired");
		return;
	}
	char nom[80];
	snprintf(nom, sizeof nom, "sauvegarde-%s.tar.gz", id);
	int h = hote(), fd = openat(h, nom, LECTURE);
	if (h >= 0)
		close(h);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size < 1 ||
	    st.st_size > MAX_OCTETS || st.st_size != nombre(t, "size") || !(c->resp.piece = fdopen(fd, "rb"))) {
		if (fd >= 0)
			close(fd);
		erreur(c, 404, "expired");
		return;
	}
	c->resp.taille_piece = (size_t)st.st_size;
	const json_t *meta = json_object_get(t, "metadata");
	const char *date = texte(meta, "date");
	int32_t nanos;
	if (!mh_rfc3339_strict(date, strlen(date), &c->resp.date_piece, &nanos))
		c->resp.date_piece = 0;
	c->resp.piece_envoyee = envoyee;
	nom_archive(c, meta);
	mh_resp_header(&c->resp, "content-type", "application/gzip");
	mh_resp_header(&c->resp, "x-content-type-options", "nosniff");
	mh_warn("sauvegarde : téléchargement par le compte %" PRId64 " (%zu octets)", acteur, c->resp.taille_piece);
}

enum operation { ETAT, DEMANDER, DEPOSER, TELECHARGER };

static void traiter(mh_ctx *c, enum operation op)
{
	int64_t acteur = 0;
	mh_resp_header(&c->resp, "cache-control", "private, no-store");
	if (!mh_sauvegarde_admin(c, &acteur) || mh_body_deferred(c))
		return;
	const char *id = nullptr;
	if (op == DEPOSER || op == TELECHARGER) {
		size_t n;
		id = mh_bases_path(c, "id", &n);
		if (!id)
			return;
		if (n != 32 || !identifiant(id)) {
			erreur(c, 400, "invalid");
			return;
		}
	}
	pthread_mutex_lock(&verrou);
	int d = depot(c->app);
	json_t *v = etat(d);
	switch (op) {
	case ETAT:
		mh_resp_json(c, 200, json_incref(v));
		break;
	case DEMANDER:
		demander(c, d, acteur, v);
		break;
	case DEPOSER:
		ajouter(c, d, acteur, id);
		break;
	case TELECHARGER:
		telecharger(c, acteur, id, v);
		break;
	}
	json_decref(v);
	if (d >= 0)
		close(d);
	pthread_mutex_unlock(&verrou);
}

void mh_h_c_seul_sauvegarde_etat(mh_ctx *c) { traiter(c, ETAT); }
void mh_h_c_seul_sauvegarde_demande(mh_ctx *c) { traiter(c, DEMANDER); }
void mh_h_c_seul_sauvegarde_depot(mh_ctx *c) { traiter(c, DEPOSER); }
void mh_h_c_seul_sauvegarde_fichier(mh_ctx *c) { traiter(c, TELECHARGER); }
