/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2026 RTK Community */
/* Export facultatif du journal du Hub. Voir mh_export_journal.md. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <event2/buffer.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/util.h>
#include <jansson.h>

#define CAPACITE 1024
#define LOT 64
#define DUREE 86400
#define FICHIER "journal.json"
#define ECRITURE ".mh-export-journal.tmp"

typedef struct {
	char flux[33];
	json_int_t dernier, acquitte, expires, echecs, refus;
	json_t *attente;
} file_journal;

/* La liste fermée empêche un code forgé de transporter des données libres.
 * Les seuls autres champs recopiés sont le niveau et le nombre d'occurrences. */
static const char *module(const char *code)
{
	static const char *const noms[] = {
		"backoffice", "rtkc_hub::poller", "rtkc_hub::error", "rtkc_hub::api::bases",
		"rtkc_hub::api::station", "rtkc_hub::api::updates", "rtkc_hub::api::rover",
		"rtkc_hub::db", "rtkc_hub::fleet", "rtkc_hub::frontal", "rtkc_hub::archive",
		"gnss_transform", "gnss_qc",
	};
	for (size_t i = 0; i < sizeof noms / sizeof noms[0]; i++)
		if (!strcmp(code, noms[i]))
			return noms[i];
	return "autre";
}

static bool valide(const char *niveau, json_int_t nombre)
{
	return (!strcmp(niveau, "warning") || !strcmp(niveau, "error")) &&
	       nombre > 0 && nombre <= INT32_MAX;
}

static json_t *projection(const char *ligne, size_t taille, json_int_t numero, json_int_t date)
{
	json_t *entree = json_loadb(ligne, taille, JSON_REJECT_DUPLICATES, nullptr), *sortie = nullptr;
	const char *origine, *niveau, *code;
	json_int_t nombre;
	if (entree && !json_unpack(entree, "{s:s,s:s,s:s,s:I}", "origin", &origine, "level", &niveau,
				   "code", &code, "count", &nombre) &&
	    !strcmp(origine, "hub") && valide(niveau, nombre))
		sortie = json_pack("{s:I,s:I,s:s,s:s,s:I}", "numero", numero, "ajoute", date,
				   "level", niveau, "code", module(code), "count", nombre);
	json_decref(entree);
	return sortie;
}

/* Vérifier aussi les données relues avant de les inclure dans un envoi. */
static bool verifier(const file_journal *f)
{
	size_t n = json_array_size(f->attente);
	if (!json_is_array(f->attente) || n > CAPACITE || f->dernier < (json_int_t)n ||
	    f->acquitte < 0 || f->acquitte > f->dernier - (json_int_t)n ||
	    f->expires < 0 || f->expires > f->dernier - (json_int_t)n || f->echecs < 0 || f->refus < 0)
		return false;
	json_int_t precedent = 0;
	for (size_t i = 0; i < n; i++) {
		const char *niveau, *code;
		json_int_t numero, date, nombre;
		if (json_unpack(json_array_get(f->attente, i), "{s:I,s:I,s:s,s:s,s:I,!}", "numero",
				&numero, "ajoute", &date, "level", &niveau, "code", &code, "count", &nombre) ||
		    numero != f->dernier - (json_int_t)(n - i - 1) || date <= 0 ||
		    date < precedent || !valide(niveau, nombre) || strcmp(code, module(code)))
			return false;
		precedent = date;
	}
	return true;
}

static bool charger(int dir, file_journal *f, bool creation)
{
	int fd = openat(dir, FICHIER, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0) {
		if (!creation || errno != ENOENT || evutil_secure_rng_init() != 0)
			return false;
		unsigned char octets[16];
		evutil_secure_rng_get_bytes(octets, sizeof octets);
		for (size_t i = 0; i < sizeof octets; i++)
			snprintf(f->flux + 2 * i, 3, "%02x", (unsigned)octets[i]);
		f->attente = json_array();
		return f->attente != nullptr;
	}
	struct stat st;
	json_t *etat = nullptr;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
	    !(st.st_mode & 077) && st.st_nlink == 1 && st.st_size <= 256 * 1024)
		etat = json_loadfd(fd, JSON_REJECT_DUPLICATES, nullptr);
	close(fd);
	const char *flux;
	json_t *liste;
	bool ok = etat && !json_unpack(etat, "{s:s,s:I,s:I,s:I,s:I,s:I,s:o,!}", "flux", &flux,
				      "dernier", &f->dernier, "acquitte", &f->acquitte, "expires",
				      &f->expires, "echecs", &f->echecs, "refus", &f->refus, "attente", &liste) &&
		  strlen(flux) == 32 && strspn(flux, "0123456789abcdef") == 32;
	if (ok) {
		memcpy(f->flux, flux, sizeof f->flux);
		f->attente = json_incref(liste);
		ok = verifier(f);
	}
	json_decref(etat);
	return ok;
}

/* Une génération complète à chaque validation, dans le même répertoire privé. */
static bool sauver(int dir, const file_journal *f)
{
	int fd = openat(dir, ECRITURE, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
	if (fd < 0)
		return false;
	json_t *etat = json_pack("{s:s,s:I,s:I,s:I,s:I,s:I,s:O}", "flux", f->flux, "dernier",
				 f->dernier, "acquitte", f->acquitte, "expires", f->expires, "echecs",
				 f->echecs, "refus", f->refus, "attente", f->attente);
	bool ok = etat && !json_dumpfd(etat, fd, JSON_COMPACT) && !fsync(fd);
	json_decref(etat);
	if (close(fd) || !ok || renameat(dir, ECRITURE, dir, FICHIER)) {
		(void)unlinkat(dir, ECRITURE, 0);
		return false;
	}
	return fsync(dir) == 0;
}

static json_int_t date_debut(const file_journal *f)
{
	return json_integer_value(json_object_get(json_array_get(f->attente, 0), "ajoute"));
}

static void purger(file_journal *f, json_int_t maintenant)
{
	while (json_array_size(f->attente) && maintenant - date_debut(f) >= DUREE) {
		json_array_remove(f->attente, 0);
		f->expires++;
	}
}

/* Un lot d'entrée entier ou rien. Limites en lignes, en octets et en mémoire. */
static bool importer(file_journal *f, json_int_t maintenant)
{
	size_t initial = json_array_size(f->attente);
	if (initial && json_integer_value(json_object_get(json_array_get(f->attente, initial - 1),
							  "ajoute")) > maintenant)
		goto refus;
	for (;;) {
		char ligne[8192];
		size_t taille = 0;
		int c;
		while ((c = getchar()) != EOF && c != '\n') {
			if (taille == sizeof ligne)
				goto refus;
			ligne[taille++] = (char)c;
		}
		if (ferror(stdin))
			goto refus;
		if (c == EOF && !taille)
			return true;
		if (json_array_size(f->attente) >= CAPACITE || f->dernier == INT64_MAX)
			goto refus;
		json_t *e = projection(ligne, taille, f->dernier + 1, maintenant);
		if (!e || json_array_append_new(f->attente, e))
			goto refus;
		f->dernier++;
	}
refus:
	while (json_array_size(f->attente) > initial) {
		json_array_remove(f->attente, initial);
		f->dernier--;
	}
	if (f->refus < INT64_MAX)
		f->refus++;
	return false;
}

typedef struct {
	struct event_base *base;
	const char *flux;
	json_int_t fin;
	bool ok;
} reponse;

static void recevoir(struct evhttp_request *req, void *arg)
{
	reponse *r = arg;
	if (req && evhttp_request_get_response_code(req) == 200) {
		struct evbuffer *corps = evhttp_request_get_input_buffer(req);
		const char *p = (const char *)evbuffer_pullup(corps, -1), *flux;
		json_int_t fin;
		json_t *j = p ? json_loadb(p, evbuffer_get_length(corps), JSON_REJECT_DUPLICATES, nullptr) : nullptr;
		r->ok = j && !json_unpack(j, "{s:s,s:I,!}", "flux", &flux, "acquitte", &fin) &&
			!strcmp(flux, r->flux) && fin == r->fin;
		json_decref(j);
	}
	event_base_loopbreak(r->base);
}

/* Une requête par lot, sans résolution de nom, mandataire ou redirection. */
static bool poster(uint16_t port, reponse *r, const char *corps)
{
	r->base = event_base_new();
	if (!r->base)
		return false;
	struct evhttp_connection *cx = evhttp_connection_base_new(r->base, nullptr, "127.0.0.1", port);
	struct evhttp_request *req = cx ? evhttp_request_new(recevoir, r) : nullptr;
	if (req) {
		char hote[32];
		snprintf(hote, sizeof hote, "127.0.0.1:%u", (unsigned)port);
		struct evkeyvalq *entetes = evhttp_request_get_output_headers(req);
		evhttp_connection_set_max_headers_size(cx, 4096);
		evhttp_connection_set_max_body_size(cx, 256);
		evhttp_connection_set_retries(cx, 0);
		const struct timeval limite = {.tv_sec = 3};
		if (evhttp_add_header(entetes, "Host", hote) ||
		    evhttp_add_header(entetes, "Content-Type", "application/json") ||
		    evhttp_add_header(entetes, "Connection", "close") ||
		    evbuffer_add(evhttp_request_get_output_buffer(req), corps, strlen(corps)) ||
		    event_base_loopexit(r->base, &limite))
			evhttp_request_free(req);
		else if (!evhttp_make_request(cx, req, EVHTTP_REQ_POST, "/journal"))
			(void)event_base_dispatch(r->base);
	}
	if (cx)
		evhttp_connection_free(cx);
	event_base_free(r->base);
	return r->ok;
}

static int envoyer(int dir, file_journal *f, uint16_t port)
{
	while (json_array_size(f->attente)) {
		size_t n = json_array_size(f->attente);
		size_t taille = n > LOT ? LOT : n;
		json_t *lot = json_array();
		if (!lot)
			return 1;
		for (size_t i = 0; i < taille; i++)
			if (json_array_append(lot, json_array_get(f->attente, i))) {
				json_decref(lot);
				return 1;
			}
		json_t *j = json_pack("{s:s,s:o}", "flux", f->flux, "evenements", lot);
		char *corps = j ? json_dumps(j, JSON_COMPACT) : nullptr;
		json_decref(j);
		if (!corps)
			return 1;
		reponse r = {.flux = f->flux, .fin = f->dernier - (json_int_t)(n - taille)};
		bool ok = poster(port, &r, corps);
		free(corps);
		if (!ok) {
			if (f->echecs < INT64_MAX)
				f->echecs++;
			return sauver(dir, f) ? 3 : 1;
		}
		f->acquitte = r.fin;
		for (size_t i = 0; i < taille; i++)
			json_array_remove(f->attente, 0);
		if (!sauver(dir, f))
			return 1;
	}
	return 0;
}

static bool indicateurs(const file_journal *f)
{
	json_int_t n = (json_int_t)json_array_size(f->attente);
	json_t *j = json_pack("{s:s,s:I,s:I,s:I,s:I,s:I,s:I,s:I,s:i,s:I}", "flux", f->flux,
			      "dernier", f->dernier, "acquitte", f->acquitte, "livres", f->dernier - n - f->expires,
			      "expires", f->expires, "echecs", f->echecs, "refus", f->refus, "en_attente", n,
			      "capacite", CAPACITE, "plus_ancien", date_debut(f));
	bool ok = j && !json_dumpf(j, stdout, JSON_COMPACT) && putchar('\n') != EOF && !fflush(stdout);
	json_decref(j);
	return ok;
}

int main(int argc, char **argv)
{
	bool ajout = argc == 3 && !strcmp(argv[1], "importer");
	bool envoi = argc == 4 && !strcmp(argv[1], "envoyer");
	unsigned long port = 0;
	if (envoi && strlen(argv[3]) <= 5 && strspn(argv[3], "0123456789") == strlen(argv[3]))
		port = strtoul(argv[3], nullptr, 10);
	if (!ajout && !(argc == 3 && !strcmp(argv[1], "etat")) && (!port || port > UINT16_MAX)) {
		fputs("Usage : mh-export-journal {importer DOSSIER | etat DOSSIER | envoyer DOSSIER PORT}\n", stderr);
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	int dir = open(argv[2], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
	struct stat st;
	file_journal f = {0};
	int rc = 1;
	json_int_t maintenant = (json_int_t)time(nullptr);
	if (dir < 0 || fstat(dir, &st) || st.st_uid != geteuid() || (st.st_mode & 077) ||
	    flock(dir, LOCK_EX | LOCK_NB) || maintenant <= 0 ||
	    !charger(dir, &f, ajout) || (unlinkat(dir, ECRITURE, 0) && errno != ENOENT))
		goto fin;
	json_int_t avant = f.expires;
	purger(&f, maintenant);
	rc = ajout && !importer(&f, maintenant) ? 4 : 0;
	if ((ajout || avant != f.expires) && !sauver(dir, &f))
		rc = 1;
	else if (envoi)
		rc = envoyer(dir, &f, (uint16_t)port);
	if (rc != 1 && !indicateurs(&f))
		rc = 1;
fin:
	if (dir >= 0)
		close(dir);
	json_decref(f.attente);
	if (rc == 1)
		fputs("File indisponible, occupée, invalide ou erreur locale. Vérifier son état.\n", stderr);
	if (rc == 3)
		fputs("Lot sans accusé valide, conservé pour reprise.\n", stderr);
	if (rc == 4)
		fputs("Import refusé en entier. Vérifier les lignes, la capacité et l'horloge.\n", stderr);
	return rc;
}
