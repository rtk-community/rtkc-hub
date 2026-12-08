/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fenêtres de maintenance déclarées (propre au hub C). Voir fenetres.h.
 *
 * Extension isolée ici (regles-c.md § 0 bis) : flock(2), hors de POSIX.1-2008 (BSD, Linux). Le
 * script deploy/maintenance-fenetre.sh prend son verrou par flock(1) sur le fichier lui-même : un
 * verrou fcntl de POSIX ne le verrait pas.
 */
#define _DEFAULT_SOURCE 1

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "chrono.h"
#include "fenetres.h"
#include "http.h"
#include "text.h"

#include "mh_common.h"

static const char *const TYPES[] = {"routeur_unifi", "box_internet", "electricite", "autre"};
static const char *const PORTEES[] = {"deux", "hub", "station"};

/* « f-<début> » : 9 à 11 chiffres (regex du relevé et du script). */
#define DEBUT_MIN ((int64_t)100000000)
#define DEBUT_MAX ((int64_t)99999999999)
/* Attente du verrou : 100 × 100 ms (flock -w 10 du script). */
enum { VERROU_ESSAIS = 100 };

static bool dans(const char *s, const char *const *liste, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (strcmp(s, liste[i]) == 0)
			return true;
	return false;
}

/* ---- règles ---- */

/* Caractère refusé dans un motif : contrôle (Cc : U+0000–U+001F, U+007F–U+009F), « " », « \ »,
 * et les séparateurs U+2028 et U+2029, que str.splitlines() du relevé prend pour une fin de
 * ligne (il couperait la déclaration en deux lignes illisibles). `s` : UTF-8 valide. */
static bool motif_refuse(const unsigned char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = s[i];
		if (c < 0x20 || c == 0x7F || c == '"' || c == '\\')
			return true;
		if (c == 0xC2 && i + 1 < n && s[i + 1] >= 0x80 && s[i + 1] <= 0x9F)
			return true;
		if (c == 0xE2 && i + 2 < n && s[i + 1] == 0x80 && (s[i + 2] == 0xA8 || s[i + 2] == 0xA9))
			return true;
	}
	return false;
}

const char *mh_fen_valider(int64_t maintenant, int64_t debut, int64_t fin, const char *type, const char *portee,
			   const char *motif, size_t motif_len)
{
	if (!type || !dans(type, TYPES, sizeof TYPES / sizeof TYPES[0]))
		return "type inconnu (routeur_unifi, box_internet, electricite ou autre)";
	if (!portee || !dans(portee, PORTEES, sizeof PORTEES / sizeof PORTEES[0]))
		return "portée inconnue (deux, hub ou station)";
	if (motif_len > 0 && (!motif || !mh_utf8_valid(motif, motif_len)))
		return "motif : texte UTF-8 attendu";
	if (motif_len > 0 && mh_utf8_chars(motif, motif_len) > MH_FEN_MOTIF_MAX)
		return "motif trop long (200 caractères au plus)";
	if (motif_len > 0 && motif_refuse((const unsigned char *)motif, motif_len))
		return "motif : ni caractère de contrôle, ni guillemet, ni barre oblique inverse";
	if (debut < maintenant - MH_FEN_DELAI_S)
		return "début plus de 10 min avant maintenant : une fenêtre se déclare avant ou au plus tard 10 min "
		       "après son début";
	if (debut < DEBUT_MIN || debut > DEBUT_MAX)
		return "début hors de la plage permise";
	if (fin <= debut)
		return "la fin doit être après le début";
	if (fin - debut > MH_FEN_DUREE_MAX_S)
		return "12 h au plus";
	return nullptr;
}

int mh_fen_motif_normal(const char *s, size_t n, mh_buf *out)
{
	bool espace = false;
	size_t debut = out->len;
	for (size_t i = 0; i < n; i++) {
		if (s[i] == ' ') {
			espace = true;
			continue;
		}
		if (espace && out->len > debut)
			mh_buf_putc(out, ' ');
		espace = false;
		mh_buf_putc(out, s[i]);
	}
	return mh_buf_failed(out) ? -1 : 0;
}

/* ---- heures et identifiants ---- */

bool mh_fen_heure(int64_t s, char out[MH_FEN_HEURE_MAX])
{
	int64_t jours = s / 86400, r = s % 86400;
	if (r < 0) {
		r += 86400;
		jours--;
	}
	int64_t y, m, d;
	mh_civil_from_days(jours, &y, &m, &d);
	if (y < 0 || y > 9999)
		return false;
	int k = snprintf(out, MH_FEN_HEURE_MAX, "%04d-%02d-%02dT%02d:%02d:%02dZ", (int)y, (int)m, (int)d,
			 (int)(r / 3600), (int)(r / 60 % 60), (int)(r % 60));
	return k == 20;
}

static bool chiffres(const char *s, size_t n, int *v)
{
	int x = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		x = x * 10 + (s[i] - '0');
	}
	*v = x;
	return true;
}

bool mh_fen_lire_heure(const char *s, size_t n, int64_t *out)
{
	if (n != 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z')
		return false;
	int y, mo, d, h, mi, se;
	if (!chiffres(s, 4, &y) || !chiffres(s + 5, 2, &mo) || !chiffres(s + 8, 2, &d) || !chiffres(s + 11, 2, &h) ||
	    !chiffres(s + 14, 2, &mi) || !chiffres(s + 17, 2, &se))
		return false;
	/* datetime de Python : années 1 à 9999, secondes 0 à 59 */
	static const int jours[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (y < 1 || mo < 1 || mo > 12 || h > 23 || mi > 59 || se > 59)
		return false;
	bool bis = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
	if (d < 1 || d > jours[mo - 1] + (mo == 2 && bis))
		return false;
	*out = mh_days_from_civil(y, mo, d) * 86400 + (int64_t)h * 3600 + (int64_t)mi * 60 + se;
	return true;
}

bool mh_fen_id_valide(const char *s, size_t n)
{
	if (n < 2 + 9 + 1 + 4 || n > 2 + 11 + 1 + 4 || s[0] != 'f' || s[1] != '-' || s[n - 5] != '-')
		return false;
	for (size_t i = 2; i < n - 5; i++)
		if (s[i] < '0' || s[i] > '9')
			return false;
	for (size_t i = n - 4; i < n; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
			return false;
	return true;
}

int mh_fen_nouvel_id(int64_t debut, char out[MH_FEN_ID_MAX])
{
	unsigned char r[2];
	/* Aléa du système par OpenSSL (RAND_bytes, alimenté par le noyau), comme src/auth.c. */
	if (debut < DEBUT_MIN || debut > DEBUT_MAX || RAND_bytes(r, 2) != 1)
		return -1;
	int k = snprintf(out, MH_FEN_ID_MAX, "f-%lld-%02x%02x", (long long)debut, r[0], r[1]);
	return k > 0 && k < MH_FEN_ID_MAX ? 0 : -1;
}

void mh_fen_par(const char *compte, size_t n, char out[MH_FEN_PAR_MAX])
{
	bool ok = n >= 1 && n <= 64;
	for (size_t i = 0; ok && i < n; i++) {
		char c = compte[i];
		ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
		     c == '_' || c == '-';
	}
	if (ok)
		snprintf(out, MH_FEN_PAR_MAX, "backoffice:%.*s", (int)n, compte);
	else
		snprintf(out, MH_FEN_PAR_MAX, "backoffice");
}

/* ---- lignes ---- */

/* json_dumps sans JSON_COMPACT : « ", " » entre les membres et « ": " » après les clés, comme le
 * printf du script ; JSON_PRESERVE_ORDER : clés dans l'ordre du script ; UTF-8 tel quel. */
static int ligne(json_t *o, mh_buf *out)
{
	if (!o)
		return -1;
	char *s = json_dumps(o, JSON_PRESERVE_ORDER);
	json_decref(o);
	if (!s)
		return -1;
	mh_buf_puts(out, s);
	mh_buf_putc(out, '\n');
	free(s);
	return mh_buf_failed(out) ? -1 : 0;
}

int mh_fen_ligne_declaration(const mh_fenetre *f, mh_buf *out)
{
	char decl[MH_FEN_HEURE_MAX], debut[MH_FEN_HEURE_MAX], fin[MH_FEN_HEURE_MAX];
	if (!mh_fen_heure(f->declaree, decl) || !mh_fen_heure(f->debut, debut) || !mh_fen_heure(f->fin, fin))
		return -1;
	return ligne(json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:s}", "id", f->id, "declaree_utc", decl,
			       "debut_utc", debut, "fin_utc", fin, "type", f->type, "portee", f->portee, "motif",
			       f->motif ? f->motif : "", "par", f->par ? f->par : "?"),
		     out);
}

int mh_fen_ligne_annulation(const char *id, int64_t quand, const char *par, mh_buf *out)
{
	char q[MH_FEN_HEURE_MAX];
	if (!mh_fen_heure(quand, q))
		return -1;
	return ligne(json_pack("{s:s, s:s, s:s}", "id", id, "annulee_utc", q, "par", par), out);
}

/* ---- lecture ---- */

void mh_fenetre_free(mh_fenetre *f)
{
	free(f->motif);
	free(f->par);
	f->motif = nullptr;
	f->par = nullptr;
}

void mh_fenetres_free(mh_fenetres *l)
{
	for (size_t i = 0; i < l->n; i++)
		mh_fenetre_free(&l->v[i]);
	free(l->v);
	l->v = nullptr;
	l->n = 0;
}

static bool heure_de(const json_t *o, const char *cle, int64_t *out)
{
	const json_t *v = json_object_get(o, cle);
	return json_is_string(v) && mh_fen_lire_heure(json_string_value(v), json_string_length(v), out);
}

/* _fenetre de fenetres.py : 1 et la fenêtre (allouée), 0 si la ligne ne compte pas, -1 mémoire. */
static int fenetre_de(const json_t *o, mh_fenetre *f)
{
	*f = (mh_fenetre){0};
	const json_t *id = json_object_get(o, "id"), *ty = json_object_get(o, "type"),
		     *po = json_object_get(o, "portee"), *mo = json_object_get(o, "motif"),
		     *pa = json_object_get(o, "par");
	if (!id || !ty || !po)
		return 0;
	if (!heure_de(o, "declaree_utc", &f->declaree) || !heure_de(o, "debut_utc", &f->debut) ||
	    !heure_de(o, "fin_utc", &f->fin))
		return 0;
	if (!json_is_string(id) || !mh_fen_id_valide(json_string_value(id), json_string_length(id)) ||
	    !json_is_string(ty) || !dans(json_string_value(ty), TYPES, sizeof TYPES / sizeof TYPES[0]) ||
	    !json_is_string(po) || !dans(json_string_value(po), PORTEES, sizeof PORTEES / sizeof PORTEES[0]))
		return 0;
	if (mo && (!json_is_string(mo) || mh_utf8_chars(json_string_value(mo), json_string_length(mo)) > MH_FEN_MOTIF_MAX))
		return 0;
	if (f->fin <= f->debut || f->fin - f->debut > MH_FEN_DUREE_MAX_S || f->declaree > f->debut + MH_FEN_DELAI_S)
		return 0;
	snprintf(f->id, sizeof f->id, "%s", json_string_value(id));
	snprintf(f->type, sizeof f->type, "%s", json_string_value(ty));
	snprintf(f->portee, sizeof f->portee, "%s", json_string_value(po));
	f->motif = strdup(mo ? json_string_value(mo) : "");
	f->par = strdup(json_is_string(pa) ? json_string_value(pa) : "?");
	if (!f->motif || !f->par) {
		mh_fenetre_free(f);
		return -1;
	}
	return 1;
}

/* Fin de ligne pour str.splitlines() de Python, hors « \n » : la ligne y serait coupée. */
static bool coupe_python(const unsigned char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = s[i];
		if (c == '\r' || c == 0x0B || c == 0x0C || (c >= 0x1C && c <= 0x1E))
			return true;
		if (c == 0xC2 && i + 1 < n && s[i + 1] == 0x85)
			return true;
		if (c == 0xE2 && i + 2 < n && s[i + 1] == 0x80 && (s[i + 2] == 0xA8 || s[i + 2] == 0xA9))
			return true;
	}
	return false;
}

typedef struct {
	char *id;
	int64_t quand;
} annulation;

static int par_debut(const void *a, const void *b)
{
	const mh_fenetre *x = a, *y = b;
	if (x->debut != y->debut)
		return x->debut < y->debut ? -1 : 1;
	return strcmp(x->id, y->id);
}

int mh_fen_analyser(const char *texte, size_t n, mh_fenetres *out)
{
	*out = (mh_fenetres){0};
	annulation *an = nullptr;
	size_t nan = 0, cap_an = 0, cap = 0;
	int rc = -1;
	for (size_t p = 0; p < n;) {
		const char *nl = memchr(texte + p, '\n', n - p);
		size_t fin = nl ? (size_t)(nl - texte) : n;
		size_t len = fin - p;
		const char *l = texte + p;
		p = nl ? fin + 1 : n;
		if (len > 0 && l[len - 1] == '\r') /* « \r\n » : une seule fin de ligne */
			len--;
		if (len == 0 || coupe_python((const unsigned char *)l, len))
			continue;
		json_error_t e;
		json_t *o = json_loadb(l, len, 0, &e);
		if (!json_is_object(o)) {
			json_decref(o);
			continue;
		}
		if (json_object_get(o, "annulee_utc")) {
			int64_t q;
			const json_t *id = json_object_get(o, "id");
			bool deja = false;
			for (size_t i = 0; json_is_string(id) && i < nan; i++)
				deja = deja || strcmp(an[i].id, json_string_value(id)) == 0;
			if (heure_de(o, "annulee_utc", &q) && json_is_string(id) && !deja) {
				if (nan == cap_an) {
					size_t c2 = cap_an ? cap_an * 2 : 8;
					annulation *t = realloc(an, c2 * sizeof *t);
					if (!t) {
						json_decref(o);
						goto out;
					}
					an = t;
					cap_an = c2;
				}
				an[nan].id = strdup(json_string_value(id));
				if (!an[nan].id) {
					json_decref(o);
					goto out;
				}
				an[nan++].quand = q;
			}
			json_decref(o);
			continue;
		}
		mh_fenetre f;
		int r = fenetre_de(o, &f);
		json_decref(o);
		if (r < 0)
			goto out;
		if (r == 0)
			continue;
		if (mh_fen_trouver(out, f.id)) { /* même id : la première déclaration compte */
			mh_fenetre_free(&f);
			continue;
		}
		if (out->n == cap) {
			size_t c2 = cap ? cap * 2 : 8;
			mh_fenetre *t = realloc(out->v, c2 * sizeof *t);
			if (!t) {
				mh_fenetre_free(&f);
				goto out;
			}
			out->v = t;
			cap = c2;
		}
		out->v[out->n++] = f;
	}
	for (size_t i = 0; i < out->n; i++)
		for (size_t k = 0; k < nan; k++)
			if (strcmp(an[k].id, out->v[i].id) == 0) {
				out->v[i].annulee = true;
				out->v[i].annulee_a = an[k].quand;
				break;
			}
	if (out->n > 1)
		qsort(out->v, out->n, sizeof out->v[0], par_debut);
	rc = 0;
out:
	for (size_t i = 0; i < nan; i++)
		free(an[i].id);
	free(an);
	if (rc != 0)
		mh_fenetres_free(out);
	return rc;
}

static int chemin_fichier(const char *dir, char out[PATH_MAX], char *err, size_t el)
{
	int k = snprintf(out, PATH_MAX, "%s/%s", dir, MH_FEN_FICHIER);
	if (k < 0 || k >= PATH_MAX) {
		snprintf(err, el, "chemin trop long : %s", dir);
		return -1;
	}
	return 0;
}

/* Fichier entier dans `b` (vide s'il manque). 0, ou -1 et le message. */
static int lire_fichier(const char *chemin, mh_buf *b, char *err, size_t el)
{
	int fd = open(chemin, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ENOENT)
			return 0;
		snprintf(err, el, "%s illisible : %s", chemin, strerror(errno));
		return -1;
	}
	int rc = -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, el, "%s : pas un fichier ordinaire", chemin);
		goto out;
	}
	for (;;) {
		char morceau[16384];
		ssize_t k = read(fd, morceau, sizeof morceau);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			snprintf(err, el, "%s illisible : %s", chemin, strerror(errno));
			goto out;
		}
		if (k == 0)
			break;
		mh_buf_put(b, morceau, (size_t)k);
		if (mh_buf_failed(b)) {
			snprintf(err, el, "%s trop gros (16 Mio au plus)", chemin);
			goto out;
		}
	}
	rc = 0;
out:
	close(fd);
	return rc;
}

int mh_fen_lire(const char *dir, mh_fenetres *out, char *err, size_t el)
{
	*out = (mh_fenetres){0};
	char chemin[PATH_MAX];
	if (chemin_fichier(dir, chemin, err, el) != 0)
		return -1;
	mh_buf b;
	mh_buf_init(&b, MH_FEN_LECTURE_MAX);
	int rc = lire_fichier(chemin, &b, err, el);
	if (rc == 0 && mh_fen_analyser(b.data ? b.data : "", b.len, out) != 0) {
		snprintf(err, el, "mémoire");
		rc = -1;
	}
	mh_buf_free(&b);
	return rc;
}

bool mh_fen_inscriptible(const char *dir)
{
	char p[PATH_MAX];
	char e[256];
	if (chemin_fichier(dir, p, e, sizeof e) != 0)
		return false;
	if (access(p, W_OK) == 0)
		return true;
	if (errno != ENOENT)
		return false;
	int k = snprintf(p, sizeof p, "%s", dir);
	if (k <= 0 || k >= (int)sizeof p)
		return false;
	for (;;) {
		struct stat st;
		if (stat(p, &st) == 0)
			return S_ISDIR(st.st_mode) && access(p, W_OK | X_OK) == 0;
		if (errno != ENOENT)
			return false;
		char *s = strrchr(p, '/');
		if (!s)
			return access(".", W_OK | X_OK) == 0;
		if (s == p) {
			p[1] = '\0';
			continue;
		}
		*s = '\0';
	}
}

/* mkdir -p, dossiers créés en 0755 (sans tenir compte de l'umask, comme mkdir -m 0755). */
static int creer_dossier(const char *dir, char *err, size_t el)
{
	char p[PATH_MAX];
	int k = snprintf(p, sizeof p, "%s", dir);
	if (k <= 0 || k >= (int)sizeof p) {
		snprintf(err, el, "chemin trop long : %s", dir);
		return -1;
	}
	for (size_t i = 1; i <= (size_t)k; i++) {
		if (p[i] != '/' && p[i] != '\0')
			continue;
		char c = p[i];
		p[i] = '\0';
		if (mkdir(p, 0755) == 0) {
			if (chmod(p, 0755) != 0) {
				snprintf(err, el, "dossier %s : %s", p, strerror(errno));
				return -1;
			}
		} else if (errno != EEXIST) {
			snprintf(err, el, "dossier %s impossible à créer : %s", p, strerror(errno));
			return -1;
		}
		p[i] = c;
	}
	struct stat st;
	if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
		snprintf(err, el, "%s : pas un dossier", dir);
		return -1;
	}
	return 0;
}

/* Ouvre le fichier et prend le verrou exclusif. Rend le descripteur, ou -1 et le message. */
static int ouvrir_verrouille(const char *dir, char chemin[PATH_MAX], char *err, size_t el)
{
	if (chemin_fichier(dir, chemin, err, el) != 0 || creer_dossier(dir, err, el) != 0)
		return -1;
	/* O_NONBLOCK : un tube nommé posé à la place du fichier ne bloque pas l'ouverture (refusé
	 * ensuite : pas un fichier ordinaire) ; sans effet sur un fichier ordinaire. */
	int fd = open(chemin, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0644);
	if (fd < 0) {
		snprintf(err, el, "%s non inscriptible : %s", chemin, strerror(errno));
		return -1;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, el, "%s : pas un fichier ordinaire", chemin);
		goto bad;
	}
	/* chmod 0644 du script : le relevé (autre compte) doit pouvoir lire le fichier. */
	if ((st.st_mode & 07777) != 0644 && st.st_uid == geteuid() && fchmod(fd, 0644) != 0) {
		snprintf(err, el, "%s : droits 0644 impossibles : %s", chemin, strerror(errno));
		goto bad;
	}
	for (int i = 0;; i++) {
		if (flock(fd, LOCK_EX | LOCK_NB) == 0)
			return fd;
		if (errno == EINTR)
			continue;
		if (errno != EWOULDBLOCK || i + 1 >= VERROU_ESSAIS) {
			snprintf(err, el, "%s occupé", chemin);
			goto bad;
		}
		struct timespec t = {.tv_sec = 0, .tv_nsec = 100 * 1000 * 1000};
		nanosleep(&t, nullptr);
	}
bad:
	close(fd);
	return -1;
}

/* Écrit la ligne entière puis fsync. 0, ou -1 et le message. */
static int ecrire(int fd, const char *chemin, const char *s, size_t n, char *err, size_t el)
{
	while (n > 0) {
		ssize_t k = write(fd, s, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0) {
			snprintf(err, el, "%s : écriture impossible : %s", chemin, k < 0 ? strerror(errno) : "0 octet");
			return -1;
		}
		s += k;
		n -= (size_t)k;
	}
	if (fsync(fd) != 0) {
		snprintf(err, el, "%s : fsync : %s", chemin, strerror(errno));
		return -1;
	}
	return 0;
}

/* Ferme le descripteur (le verrou tombe avec lui) ; une erreur de close compte. */
static int fermer(int fd, int rc, const char *chemin, char *err, size_t el)
{
	if (close(fd) != 0 && rc == 0) {
		snprintf(err, el, "%s : %s", chemin, strerror(errno));
		return -1;
	}
	return rc;
}

int mh_fen_ajouter(const char *dir, const char *l, size_t n, char *err, size_t el)
{
	char chemin[PATH_MAX];
	int fd = ouvrir_verrouille(dir, chemin, err, el);
	if (fd < 0)
		return -1;
	return fermer(fd, ecrire(fd, chemin, l, n, err, el), chemin, err, el);
}

/* `aiguille` apparaît-elle dans `b` ? */
static bool contient(const mh_buf *b, const char *aiguille, size_t k)
{
	for (size_t i = 0; b->data && i + k <= b->len; i++)
		if (memcmp(b->data + i, aiguille, k) == 0)
			return true;
	return false;
}

int mh_fen_declarer(const char *dir, mh_fenetre *f, char *err, size_t el)
{
	const char *refus = mh_fen_valider(f->declaree, f->debut, f->fin, f->type, f->portee, f->motif,
					   f->motif ? strlen(f->motif) : 0);
	if (refus) {
		snprintf(err, el, "%s", refus);
		return 1;
	}
	char chemin[PATH_MAX];
	int fd = ouvrir_verrouille(dir, chemin, err, el);
	if (fd < 0)
		return -1;
	int rc = -1;
	mh_buf b, l;
	mh_buf_init(&b, MH_FEN_LECTURE_MAX);
	mh_buf_init(&l, 0);
	if (lire_fichier(chemin, &b, err, el) != 0)
		goto out;
	/* Id absent de tout le fichier (déclaration ou annulation, même illisible) : une annulation
	 * orpheline du même id annulerait la nouvelle fenêtre pour le relevé. */
	bool libre = false;
	for (int essai = 0; essai < 16 && !libre; essai++) {
		char q[MH_FEN_ID_MAX + 2];
		if (mh_fen_nouvel_id(f->debut, f->id) != 0) {
			snprintf(err, el, "aléa indisponible");
			goto out;
		}
		int k = snprintf(q, sizeof q, "\"%s\"", f->id);
		libre = k > 0 && !contient(&b, q, (size_t)k);
	}
	if (!libre) {
		snprintf(err, el, "aucun identifiant libre pour ce début");
		goto out;
	}
	if (mh_fen_ligne_declaration(f, &l) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	rc = ecrire(fd, chemin, l.data, l.len, err, el);
out:
	mh_buf_free(&b);
	mh_buf_free(&l);
	return fermer(fd, rc, chemin, err, el);
}

int mh_fen_annuler(const char *dir, const char *id, int64_t maintenant, const char *par, mh_fenetre *out, char *err,
		   size_t el)
{
	*out = (mh_fenetre){0};
	char chemin[PATH_MAX];
	int fd = ouvrir_verrouille(dir, chemin, err, el);
	if (fd < 0)
		return -1;
	int rc = -1;
	mh_buf b, l;
	mh_fenetres liste = {0};
	mh_buf_init(&b, MH_FEN_LECTURE_MAX);
	mh_buf_init(&l, 0);
	if (lire_fichier(chemin, &b, err, el) != 0)
		goto out;
	if (mh_fen_analyser(b.data ? b.data : "", b.len, &liste) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	const mh_fenetre *f = mh_fen_trouver(&liste, id);
	if (!f) {
		rc = MH_FEN_INCONNUE;
		goto out;
	}
	if (f->annulee) {
		rc = MH_FEN_DEJA_ANNULEE;
		goto out;
	}
	*out = *f;
	out->motif = strdup(f->motif);
	out->par = strdup(f->par);
	out->annulee = true;
	out->annulee_a = maintenant;
	if (!out->motif || !out->par || mh_fen_ligne_annulation(id, maintenant, par, &l) != 0) {
		mh_fenetre_free(out);
		snprintf(err, el, "mémoire");
		goto out;
	}
	rc = ecrire(fd, chemin, l.data, l.len, err, el);
	if (rc != 0)
		mh_fenetre_free(out);
out:
	mh_fenetres_free(&liste);
	mh_buf_free(&b);
	mh_buf_free(&l);
	return fermer(fd, rc, chemin, err, el);
}

/* ---- états ---- */

int64_t mh_fen_fin_effective(const mh_fenetre *f)
{
	if (f->annulee && f->annulee_a > f->debut && f->annulee_a < f->fin)
		return f->annulee_a;
	return f->fin;
}

mh_fen_etat mh_fen_etat_a(const mh_fenetre *f, int64_t maintenant)
{
	if (f->annulee && f->annulee_a <= f->debut)
		return MH_FEN_ANNULEE;
	if (maintenant < f->debut)
		return MH_FEN_A_VENIR;
	if (maintenant < mh_fen_fin_effective(f))
		return MH_FEN_EN_COURS;
	return MH_FEN_FINIE;
}

const char *mh_fen_etat_nom(mh_fen_etat e)
{
	switch (e) {
	case MH_FEN_A_VENIR:
		return "a_venir";
	case MH_FEN_EN_COURS:
		return "en_cours";
	case MH_FEN_FINIE:
		return "finie";
	case MH_FEN_ANNULEE:
		return "annulee";
	}
	return "?";
}

const mh_fenetre *mh_fen_trouver(const mh_fenetres *l, const char *id)
{
	for (size_t i = 0; i < l->n; i++)
		if (strcmp(l->v[i].id, id) == 0)
			return &l->v[i];
	return nullptr;
}

json_t *mh_fen_json(const mh_fenetre *f, int64_t maintenant)
{
	char decl[MH_FEN_HEURE_MAX], debut[MH_FEN_HEURE_MAX], fin[MH_FEN_HEURE_MAX], an[MH_FEN_HEURE_MAX];
	if (!mh_fen_heure(f->declaree, decl) || !mh_fen_heure(f->debut, debut) || !mh_fen_heure(f->fin, fin))
		return nullptr;
	json_t *annulee = json_null();
	if (f->annulee)
		annulee = mh_fen_heure(f->annulee_a, an) ? json_string(an) : nullptr;
	if (!annulee)
		return nullptr;
	return json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:o, s:s}", "id", f->id, "declared_at", decl, "start",
			 debut, "end", fin, "kind", f->type, "scope", f->portee, "reason", f->motif ? f->motif : "",
			 "by", f->par ? f->par : "?", "cancelled_at", annulee, "state",
			 mh_fen_etat_nom(mh_fen_etat_a(f, maintenant)));
}
